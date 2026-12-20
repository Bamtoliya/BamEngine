#include "BinaryDDC.h"
#include "LZ4Compressor.h"
#include "PakFormat.h"
#include "PlatformPath.h"
#include "Unicode.h"

#include <archive/ArchiveResult.h>
#include <archive/BeveArchive.h>
#include <glaze/beve.hpp>
#include <glaze/json.hpp>
#include <glaze/json/generic.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <limits>
#include <system_error>
#include <thread>

namespace Engine::BinaryDDCDetail
{
    constexpr std::array<uint32, 256> BuildCrc32Table() noexcept
    {
        std::array<uint32, 256> table{};
        for (uint32 i = 0; i < 256u; ++i)
        {
            uint32 c = i;
            for (int bit = 0; bit < 8; ++bit)
            {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            table[i] = c;
        }
        return table;
    }

    constexpr auto kCrc32Table = BuildCrc32Table();

    std::string NormalizeKeyToken(std::string_view token)
    {
        std::string out;
        out.reserve(token.size());
        for (char ch : token)
        {
            const char normalized = (ch == '\\') ? '/' : ch;
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(normalized))));
        }
        return out;
    }

    void HashFeedBytes(uint64& hash, const void* data, size_t size) noexcept
    {
        constexpr uint64 kFnvPrime = 1099511628211ULL;
        const auto* bytes = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < size; ++i)
        {
            hash ^= static_cast<uint64>(bytes[i]);
            hash *= kFnvPrime;
        }
    }

    void HashFeedU32(uint64& hash, uint32 value) noexcept
    {
        uint8 buf[4];
        WriteUint32LE(buf, value);
        HashFeedBytes(hash, buf, sizeof(buf));
    }

    void HashFeedU64(uint64& hash, uint64 value) noexcept
    {
        uint8 buf[8];
        WriteUint64LE(buf, value);
        HashFeedBytes(hash, buf, sizeof(buf));
    }

    uint64 ComputeSlotHash64(const DDCKey& key) noexcept
    {
        constexpr uint64 kFnvOffset = 14695981039346656037ULL;
        uint64 hash = kFnvOffset;
        const std::string normUri = NormalizeKeyToken(key.AssetUri);
        const std::string normType = NormalizeKeyToken(key.AssetType);
        HashFeedBytes(hash, normUri.data(), normUri.size());
        const uint8 sep = 0x1Fu;
        HashFeedBytes(hash, &sep, 1);
        HashFeedBytes(hash, normType.data(), normType.size());
        HashFeedBytes(hash, &sep, 1);
        HashFeedU32(hash, key.FormatVersion);
        return hash;
    }

    std::string MakePathKey(const std::filesystem::path& path)
    {
        std::string utf8;
        if (!Unicode::TryWideToUtf8(path.generic_wstring(), utf8))
            utf8 = path.generic_string();
        return NormalizeKeyToken(utf8);
    }

    struct DiskEntryRecord
    {
        std::filesystem::path Path;
        std::string PathKey;
        uint64 SizeBytes = 0;
        uint64 AccessRank = 0;
        int64 WriteTimeTick = 0;
    };

    std::atomic<uint64> g_TempWriteSequence{ 0 };
}

BEGIN(Engine)

BinaryDDC::BinaryDDC() = default;

BinaryDDC::BinaryDDC(std::filesystem::path rootDirectory)
    : m_RootDirectory(std::move(rootDirectory))
    , m_HasExplicitRoot(true)
{
}

BinaryDDC& BinaryDDC::Get() noexcept
{
    static BinaryDDC s_Instance;
    return s_Instance;
}

void BinaryDDC::SetRootDirectory(const std::filesystem::path& rootDirectory)
{
    std::unique_lock lock(m_Mutex);
    m_RootDirectory = rootDirectory;
    m_HasExplicitRoot = !rootDirectory.empty();
    {
        std::lock_guard metaLock(m_MetaMutex);
        m_AccessOrder.clear();
    }
}

std::filesystem::path BinaryDDC::GetRootDirectory() const
{
    std::shared_lock lock(m_Mutex);
    return ResolveRootLocked();
}

void BinaryDDC::SetEnabled(bool enabled) noexcept
{
    m_Enabled.store(enabled, std::memory_order_release);
}

bool BinaryDDC::IsEnabled() const noexcept
{
    return m_Enabled.load(std::memory_order_acquire);
}

uint64 BinaryDDC::ComputeContentHash64(std::span<const uint8_t> bytes) noexcept
{
    return ComputePakHash64(bytes.data(), bytes.size());
}

uint64 BinaryDDC::ComputeContentHash64(std::string_view text) noexcept
{
    return ComputePakHash64(text.data(), text.size());
}

uint64 BinaryDDC::ComputeKeyHash64(const DDCKey& key) noexcept
{
    uint64 hash = BinaryDDCDetail::ComputeSlotHash64(key);
    BinaryDDCDetail::HashFeedU64(hash, key.ContentHash);
    return hash;
}

uint32 BinaryDDC::ComputeCrc32(std::span<const uint8_t> bytes) noexcept
{
    uint32 crc = 0xFFFFFFFFu;
    for (uint8_t b : bytes)
    {
        crc = BinaryDDCDetail::kCrc32Table[(crc ^ b) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

std::filesystem::path BinaryDDC::ResolveRootLocked() const
{
    if (m_HasExplicitRoot && !m_RootDirectory.empty())
        return m_RootDirectory;

    const auto& projectRoot = PlatformPath::GetProjectRoot();
    if (!projectRoot.empty())
        return projectRoot / ".bam" / "ddc";

    std::error_code ec;
    const auto cwd = std::filesystem::current_path(ec);
    if (!ec && !cwd.empty())
        return cwd / ".bam" / "ddc";

    return std::filesystem::path(".bam") / "ddc";
}

std::filesystem::path BinaryDDC::BuildEntryPathLocked(const DDCKey& key, uint64& outKeyHash) const
{
    outKeyHash = ComputeKeyHash64(key);
    char bucket[8];
    char filename[32];
    std::snprintf(bucket, sizeof(bucket), "%02x", static_cast<unsigned>((outKeyHash >> 56) & 0xFFu));
    std::snprintf(filename, sizeof(filename), "%016llx.bddc", static_cast<unsigned long long>(outKeyHash));
    return ResolveRootLocked() / bucket / filename;
}

std::filesystem::path BinaryDDC::GetEntryFilePath(const DDCKey& key) const
{
    std::shared_lock lock(m_Mutex);
    uint64 keyHash = 0;
    return BuildEntryPathLocked(key, keyHash);
}

bool BinaryDDC::Contains(const DDCKey& key) const
{
    if (!IsEnabled())
        return false;

    std::shared_lock lock(m_Mutex);
    uint64 keyHash = 0;
    const auto path = BuildEntryPathLocked(key, keyHash);
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}

bool BinaryDDC::TryGet(const DDCKey& key, std::vector<uint8_t>& outBytes) const
{
    outBytes.clear();
    if (!IsEnabled())
    {
        std::lock_guard metaLock(m_MetaMutex);
        ++m_Stats.MissCount;
        return false;
    }

    std::shared_lock lock(m_Mutex);
    uint64 expectedKeyHash = 0;
    const auto entryPath = BuildEntryPathLocked(key, expectedKeyHash);

    std::ifstream file(entryPath, std::ios::binary | std::ios::ate);
    if (!file.is_open())
    {
        std::lock_guard metaLock(m_MetaMutex);
        ++m_Stats.MissCount;
        return false;
    }

    const std::streamsize fileSize = file.tellg();
    if (fileSize < static_cast<std::streamsize>(BDDC_HEADER_SIZE))
    {
        std::lock_guard metaLock(m_MetaMutex);
        ++m_Stats.MissCount;
        ++m_Stats.CorruptionCount;
        return false;
    }

    file.seekg(0, std::ios::beg);
    uint8 headerBuf[BDDC_HEADER_SIZE];
    if (!file.read(reinterpret_cast<char*>(headerBuf), static_cast<std::streamsize>(BDDC_HEADER_SIZE)))
    {
        std::lock_guard metaLock(m_MetaMutex);
        ++m_Stats.MissCount;
        ++m_Stats.CorruptionCount;
        return false;
    }

    const uint32 magic = ReadUint32LE(headerBuf + 0);
    const uint32 headerVersion = ReadUint32LE(headerBuf + 4);
    const uint32 formatVersion = ReadUint32LE(headerBuf + 8);
    const uint32 flags = ReadUint32LE(headerBuf + 12);
    const uint64 contentHash = ReadUint64LE(headerBuf + 16);
    const uint64 storedKeyHash = ReadUint64LE(headerBuf + 24);
    const uint32 payloadSize = ReadUint32LE(headerBuf + 32);
    const uint32 uncompressedSize = ReadUint32LE(headerBuf + 36);
    const uint32 expectedPayloadCrc = ReadUint32LE(headerBuf + 40);
    const uint32 expectedHeaderCrc = ReadUint32LE(headerBuf + 44);

    const uint32 actualHeaderCrc = ComputeCrc32(std::span<const uint8_t>(headerBuf, BDDC_HEADER_SIZE - 4u));
    if (actualHeaderCrc != expectedHeaderCrc ||
        magic != BDDC_MAGIC ||
        headerVersion != BDDC_HEADER_VERSION ||
        formatVersion != key.FormatVersion ||
        contentHash != key.ContentHash ||
        storedKeyHash != expectedKeyHash ||
        uncompressedSize > BDDC_MAX_ENTRY_BYTES ||
        static_cast<uint64>(fileSize) != static_cast<uint64>(BDDC_HEADER_SIZE) + payloadSize)
    {
        std::lock_guard metaLock(m_MetaMutex);
        ++m_Stats.MissCount;
        ++m_Stats.CorruptionCount;
        return false;
    }

    std::vector<uint8_t> payload(payloadSize);
    if (payloadSize > 0)
    {
        if (!file.read(reinterpret_cast<char*>(payload.data()), static_cast<std::streamsize>(payloadSize)))
        {
            std::lock_guard metaLock(m_MetaMutex);
            ++m_Stats.MissCount;
            ++m_Stats.CorruptionCount;
            return false;
        }
    }

    const uint32 actualPayloadCrc = ComputeCrc32(payload);
    if (actualPayloadCrc != expectedPayloadCrc)
    {
        std::lock_guard metaLock(m_MetaMutex);
        ++m_Stats.MissCount;
        ++m_Stats.CorruptionCount;
        return false;
    }

    if ((flags & BDDC_FLAG_COMPRESSED_LZ4) != 0u)
    {
        if (!LZ4Compressor::Decompress(payload, uncompressedSize, outBytes))
        {
            outBytes.clear();
            std::lock_guard metaLock(m_MetaMutex);
            ++m_Stats.MissCount;
            ++m_Stats.CorruptionCount;
            return false;
        }
    }
    else
    {
        if (payloadSize != uncompressedSize)
        {
            std::lock_guard metaLock(m_MetaMutex);
            ++m_Stats.MissCount;
            ++m_Stats.CorruptionCount;
            return false;
        }
        outBytes = std::move(payload);
    }

    {
        std::lock_guard metaLock(m_MetaMutex);
        ++m_Stats.HitCount;
        m_Stats.BytesRead += static_cast<uint64>(BDDC_HEADER_SIZE) + payloadSize;
        m_AccessOrder[BinaryDDCDetail::MakePathKey(entryPath)] = ++m_AccessCounter;
    }
    return true;
}

bool BinaryDDC::Put(const DDCKey& key, std::span<const uint8_t> bytes, bool enableCompression)
{
    if (!IsEnabled())
        return false;

    if (bytes.size() > BDDC_MAX_ENTRY_BYTES || bytes.size() > static_cast<size_t>((std::numeric_limits<uint32>::max)()))
        return false;

    std::vector<uint8_t> compressedBuffer;
    std::span<const uint8_t> payloadSpan = bytes;
    uint32 flags = 0;

    if (enableCompression && bytes.size() >= BDDC_MIN_COMPRESS_BYTES)
    {
        if (LZ4Compressor::Compress(bytes, compressedBuffer) && compressedBuffer.size() < bytes.size())
        {
            payloadSpan = compressedBuffer;
            flags |= BDDC_FLAG_COMPRESSED_LZ4;
        }
    }

    if (payloadSpan.size() > static_cast<size_t>((std::numeric_limits<uint32>::max)()))
        return false;

    std::unique_lock lock(m_Mutex);
    uint64 keyHash = 0;
    const auto entryPath = BuildEntryPathLocked(key, keyHash);

    std::error_code ec;
    if (entryPath.has_parent_path())
    {
        std::filesystem::create_directories(entryPath.parent_path(), ec);
        if (ec)
            return false;
    }

    uint8 headerBuf[BDDC_HEADER_SIZE] = {};
    WriteUint32LE(headerBuf + 0, BDDC_MAGIC);
    WriteUint32LE(headerBuf + 4, BDDC_HEADER_VERSION);
    WriteUint32LE(headerBuf + 8, key.FormatVersion);
    WriteUint32LE(headerBuf + 12, flags);
    WriteUint64LE(headerBuf + 16, key.ContentHash);
    WriteUint64LE(headerBuf + 24, keyHash);
    WriteUint32LE(headerBuf + 32, static_cast<uint32>(payloadSpan.size()));
    WriteUint32LE(headerBuf + 36, static_cast<uint32>(bytes.size()));
    WriteUint32LE(headerBuf + 40, ComputeCrc32(payloadSpan));
    WriteUint32LE(headerBuf + 44, ComputeCrc32(std::span<const uint8_t>(headerBuf, BDDC_HEADER_SIZE - 4u)));

    const uint64 seq = ++BinaryDDCDetail::g_TempWriteSequence;
    auto tempPath = entryPath;
    tempPath += "." + std::to_string(seq) + ".tmp";

    {
        std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open())
            return false;

        out.write(reinterpret_cast<const char*>(headerBuf), static_cast<std::streamsize>(BDDC_HEADER_SIZE));
        if (!payloadSpan.empty())
        {
            out.write(reinterpret_cast<const char*>(payloadSpan.data()), static_cast<std::streamsize>(payloadSpan.size()));
        }
        out.flush();
        if (!out.good())
        {
            out.close();
            std::filesystem::remove(tempPath, ec);
            return false;
        }
    }

    std::filesystem::rename(tempPath, entryPath, ec);
    if (ec)
    {
        // Fallback for filesystems where rename does not overwrite existing files.
        std::error_code rmEc;
        std::filesystem::remove(entryPath, rmEc);
        ec.clear();
        std::filesystem::rename(tempPath, entryPath, ec);
        if (ec)
        {
            std::filesystem::remove(tempPath, rmEc);
            return false;
        }
    }

    {
        std::lock_guard metaLock(m_MetaMutex);
        ++m_Stats.PutCount;
        if ((flags & BDDC_FLAG_COMPRESSED_LZ4) != 0u)
            ++m_Stats.CompressedPutCount;
        m_Stats.BytesWritten += static_cast<uint64>(BDDC_HEADER_SIZE) + payloadSpan.size();
        m_AccessOrder[BinaryDDCDetail::MakePathKey(entryPath)] = ++m_AccessCounter;
    }
    return true;
}

bool BinaryDDC::Invalidate(const DDCKey& key)
{
    std::unique_lock lock(m_Mutex);
    uint64 keyHash = 0;
    const auto entryPath = BuildEntryPathLocked(key, keyHash);
    std::error_code ec;
    const bool removed = std::filesystem::remove(entryPath, ec);
    if (removed)
    {
        std::lock_guard metaLock(m_MetaMutex);
        m_AccessOrder.erase(BinaryDDCDetail::MakePathKey(entryPath));
    }
    return removed && !ec;
}

size_t BinaryDDC::EvictIfExceedsBudget(uint64 maxBytes)
{
    std::unique_lock lock(m_Mutex);
    const auto root = ResolveRootLocked();
    std::error_code ec;
    if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec))
        return 0;

    std::vector<BinaryDDCDetail::DiskEntryRecord> records;
    uint64 totalBytes = 0;

    {
        std::lock_guard metaLock(m_MetaMutex);
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, ec))
        {
            if (ec)
                break;
            if (!entry.is_regular_file(ec))
                continue;
            if (entry.path().extension() != ".bddc")
                continue;

            const uint64 sz = entry.file_size(ec);
            if (ec)
                continue;
            const auto wt = entry.last_write_time(ec);
            const int64 writeTick = ec ? 0 : static_cast<int64>(wt.time_since_epoch().count());

            const std::string pkey = BinaryDDCDetail::MakePathKey(entry.path());
            uint64 rank = 0;
            if (auto it = m_AccessOrder.find(pkey); it != m_AccessOrder.end())
                rank = it->second;

            totalBytes += sz;
            records.push_back({ entry.path(), pkey, sz, rank, writeTick });
        }
    }

    if (totalBytes <= maxBytes)
        return 0;

    // LRU order: entries without in-memory access rank (cold from prior run) come first by writeTime,
    // followed by entries with lower monotonic AccessRank (least recently used first).
    std::sort(records.begin(), records.end(), [](const auto& lhs, const auto& rhs)
    {
        const bool lhsTracked = lhs.AccessRank != 0;
        const bool rhsTracked = rhs.AccessRank != 0;
        if (lhsTracked != rhsTracked)
            return !lhsTracked;
        if (lhsTracked && lhs.AccessRank != rhs.AccessRank)
            return lhs.AccessRank < rhs.AccessRank;
        if (lhs.WriteTimeTick != rhs.WriteTimeTick)
            return lhs.WriteTimeTick < rhs.WriteTimeTick;
        return lhs.PathKey < rhs.PathKey;
    });

    size_t evictedCount = 0;
    for (const auto& rec : records)
    {
        if (totalBytes <= maxBytes)
            break;

        std::error_code rmEc;
        if (std::filesystem::remove(rec.Path, rmEc) && !rmEc)
        {
            totalBytes = (totalBytes > rec.SizeBytes) ? (totalBytes - rec.SizeBytes) : 0;
            ++evictedCount;
            std::lock_guard metaLock(m_MetaMutex);
            m_AccessOrder.erase(rec.PathKey);
        }
    }

    if (evictedCount > 0)
    {
        std::lock_guard metaLock(m_MetaMutex);
        m_Stats.EvictionCount += static_cast<uint64>(evictedCount);
    }

    return evictedCount;
}

void BinaryDDC::Clear()
{
    std::unique_lock lock(m_Mutex);
    const auto root = ResolveRootLocked();
    std::error_code ec;
    if (std::filesystem::exists(root, ec))
    {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, ec))
        {
            if (ec)
                break;
            if (entry.is_regular_file(ec) && entry.path().extension() == ".bddc")
            {
                std::error_code rmEc;
                std::filesystem::remove(entry.path(), rmEc);
            }
        }
    }
    std::lock_guard metaLock(m_MetaMutex);
    m_AccessOrder.clear();
}

uint64 BinaryDDC::GetTotalDiskBytes() const
{
    std::shared_lock lock(m_Mutex);
    const auto root = ResolveRootLocked();
    std::error_code ec;
    if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec))
        return 0;

    uint64 totalBytes = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, ec))
    {
        if (ec)
            break;
        if (entry.is_regular_file(ec) && entry.path().extension() == ".bddc")
        {
            const uint64 sz = entry.file_size(ec);
            if (!ec)
                totalBytes += sz;
        }
    }
    return totalBytes;
}

DDCStats BinaryDDC::GetStats() const
{
    std::lock_guard metaLock(m_MetaMutex);
    return m_Stats;
}

void BinaryDDC::ResetStats()
{
    std::lock_guard metaLock(m_MetaMutex);
    m_Stats = {};
}

archive::ArchiveResult BinaryDDC::LoadJsonBytesAsBeveCached(
    std::string_view assetUri,
    std::string_view assetType,
    std::span<const uint8_t> rawJsonBytes,
    archive::BeveArchive& outArchive,
    uint32 formatVersion,
    bool* outWasCacheHit)
{
    if (outWasCacheHit)
        *outWasCacheHit = false;

    const DDCKey key{
        std::string(assetUri),
        std::string(assetType),
        ComputeContentHash64(rawJsonBytes),
        formatVersion
    };

    if (IsEnabled())
    {
        std::vector<uint8_t> cachedBeve;
        if (TryGet(key, cachedBeve))
        {
            const auto decodeRes = outArchive.Decode(
                std::string_view(reinterpret_cast<const char*>(cachedBeve.data()), cachedBeve.size()));
            if (decodeRes)
            {
                if (outWasCacheHit)
                    *outWasCacheHit = true;
                return {};
            }
            // Cached payload failed BEVE decode: evict and recook from JSON.
            Invalidate(key);
        }
    }

    std::string_view jsonView(reinterpret_cast<const char*>(rawJsonBytes.data()), rawJsonBytes.size());
    constexpr std::string_view kUtf8Bom{ "\xEF\xBB\xBF", 3 };
    if (jsonView.starts_with(kUtf8Bom))
        jsonView.remove_prefix(kUtf8Bom.size());

    std::string jsonText(jsonView);
    if (glz::validate_json(jsonText))
        return { archive::ArchiveErrorCode::InvalidDocument, {} };

    glz::generic_u64 parsedDoc;
    if (glz::read_json(parsedDoc, jsonText) || !parsedDoc.is_object())
        return { archive::ArchiveErrorCode::InvalidDocument, {} };

    std::string beveDocument;
    if (glz::write_beve(parsedDoc, beveDocument))
        return { archive::ArchiveErrorCode::SerializationFailed, {} };

    if (IsEnabled() && !beveDocument.empty())
    {
        const std::span<const uint8_t> beveSpan(
            reinterpret_cast<const uint8_t*>(beveDocument.data()), beveDocument.size());
        static_cast<void>(Put(key, beveSpan, true));
    }

    return outArchive.Decode(beveDocument);
}

END
