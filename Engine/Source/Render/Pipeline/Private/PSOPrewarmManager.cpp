#include "PSOPrewarmManager.h"
#include "BinaryDDC.h"
#include "JobSystem.h"
#include "PakArchive.h"
#include "PakFormat.h"
#include "PipelineManager.h"
#include "PlatformPath.h"
#include "RHI.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <fstream>
#include <memory>
#include <system_error>

namespace Engine::PSOPrewarmDetail
{
    constexpr uint32 kMaxManifestEntries = 100'000u;
    constexpr uint16 kMaxDebugNameBytes = 512u;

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

    void HashFeedU8(uint64& hash, uint8 v) noexcept { HashFeedBytes(hash, &v, 1); }

    void HashFeedU16(uint64& hash, uint16 v) noexcept
    {
        uint8 b[2];
        WriteUint16LE(b, v);
        HashFeedBytes(hash, b, sizeof(b));
    }

    void HashFeedU32(uint64& hash, uint32 v) noexcept
    {
        uint8 b[4];
        WriteUint32LE(b, v);
        HashFeedBytes(hash, b, sizeof(b));
    }

    void HashFeedU64(uint64& hash, uint64 v) noexcept
    {
        uint8 b[8];
        WriteUint64LE(b, v);
        HashFeedBytes(hash, b, sizeof(b));
    }

    uint64 HashShaderSlot(uint64 hash, uint8 slotIndex, const RHIShader* shader) noexcept
    {
        HashFeedU8(hash, slotIndex);
        if (!shader)
        {
            HashFeedU8(hash, 0);
            return hash;
        }
        HashFeedU8(hash, 1);
        HashFeedU32(hash, static_cast<uint32>(shader->GetShaderType()));
        const auto& entryPoint = shader->GetEntryPoint();
        HashFeedU32(hash, static_cast<uint32>(entryPoint.size()));
        if (!entryPoint.empty())
            HashFeedBytes(hash, entryPoint.data(), entryPoint.size());

        const auto& bytecode = shader->GetRawShaderBytecode();
        HashFeedU64(hash, static_cast<uint64>(bytecode.size()));
        if (!bytecode.empty())
        {
            HashFeedBytes(hash, bytecode.data(), bytecode.size());
        }
        else
        {
            // Fallback identity when bytecode is not retained on CPU
            HashFeedU64(hash, reinterpret_cast<uintptr_t>(shader));
        }
        return hash;
    }

    uint64 ComputeShaderHash(const RHIPipelineDesc& desc) noexcept
    {
        uint64 hash = 14695981039346656037ULL;
        hash = HashShaderSlot(hash, 0, desc.vertexShader);
        hash = HashShaderSlot(hash, 1, desc.pixelShader);
        hash = HashShaderSlot(hash, 2, desc.computeShader);
        hash = HashShaderSlot(hash, 3, desc.geometryShader);
        hash = HashShaderSlot(hash, 4, desc.hullShader);
        hash = HashShaderSlot(hash, 5, desc.domainShader);
        return hash;
    }

    uint64 ComputeVertexLayoutHash(const RHIPipelineDesc& desc) noexcept
    {
        uint64 hash = 14695981039346656037ULL;
        HashFeedU32(hash, static_cast<uint32>(desc.inputLayouts.size()));
        for (const auto& layout : desc.inputLayouts)
        {
            HashFeedU32(hash, layout.stride);
            HashFeedU32(hash, static_cast<uint32>(layout.inputRate));
            HashFeedU32(hash, layout.instanceDataStepRate);
            HashFeedU32(hash, static_cast<uint32>(layout.elements.size()));
            for (const auto& el : layout.elements)
            {
                HashFeedU32(hash, static_cast<uint32>(el.semanticName.size()));
                if (!el.semanticName.empty())
                    HashFeedBytes(hash, el.semanticName.data(), el.semanticName.size());
                HashFeedU32(hash, el.semanticIndex);
                HashFeedU32(hash, el.location);
                HashFeedU32(hash, static_cast<uint32>(el.format));
                HashFeedU32(hash, el.offset);
            }
        }
        return hash;
    }

    uint64 ComputeRenderTargetFormatHash(const RHIPipelineDesc& desc) noexcept
    {
        uint64 hash = 14695981039346656037ULL;
        const uint32 count = (std::min)(desc.colorAttachmentCount, static_cast<uint32>(MAX_RENDER_TARGET_COUNT));
        HashFeedU32(hash, count);
        for (uint32 i = 0; i < count; ++i)
            HashFeedU16(hash, static_cast<uint16>(desc.colorAttachmentFormats[i]));
        HashFeedU16(hash, static_cast<uint16>(desc.depthStencilAttachmentFormat));
        return hash;
    }

    uint64 ComputeCombinedPipelineKey(const PSOManifestEntry& entry) noexcept
    {
        uint64 hash = 14695981039346656037ULL;
        HashFeedU64(hash, entry.ShaderHash);
        HashFeedU64(hash, entry.VertexLayoutHash);
        HashFeedU64(hash, entry.RenderTargetFormatHash);

        HashFeedU8(hash, entry.BlendState.Enable ? 1u : 0u);
        HashFeedU8(hash, entry.BlendState.EnableColorWriteMask ? 1u : 0u);
        HashFeedU8(hash, entry.BlendState.SrcColor);
        HashFeedU8(hash, entry.BlendState.DstColor);
        HashFeedU8(hash, entry.BlendState.ColorBlendOp);
        HashFeedU8(hash, entry.BlendState.SrcAlpha);
        HashFeedU8(hash, entry.BlendState.DstAlpha);
        HashFeedU8(hash, entry.BlendState.AlphaBlendOp);
        HashFeedU8(hash, entry.BlendState.ColorWriteMask);

        HashFeedU8(hash, entry.RasterState.PipelineType);
        HashFeedU8(hash, entry.RasterState.FillMode);
        HashFeedU8(hash, entry.RasterState.CullMode);
        HashFeedU8(hash, entry.RasterState.FrontFace);
        HashFeedU8(hash, entry.RasterState.Topology);
        HashFeedU8(hash, entry.RasterState.DepthClipEnable ? 1u : 0u);

        HashFeedU8(hash, entry.DepthStencilState.DepthTestEnable ? 1u : 0u);
        HashFeedU8(hash, entry.DepthStencilState.DepthWriteEnable ? 1u : 0u);
        HashFeedU8(hash, entry.DepthStencilState.DepthCompareOp);
        HashFeedU8(hash, entry.DepthStencilState.StencilTestEnable ? 1u : 0u);
        HashFeedU8(hash, entry.DepthStencilState.StencilReadMask);
        HashFeedU8(hash, entry.DepthStencilState.StencilWriteMask);
        HashFeedU8(hash, entry.DepthStencilState.StencilFailOp);
        HashFeedU8(hash, entry.DepthStencilState.StencilDepthFailOp);
        HashFeedU8(hash, entry.DepthStencilState.StencilPassOp);
        HashFeedU8(hash, entry.DepthStencilState.StencilCompareOp);
        return hash;
    }

    void AppendU8(std::vector<uint8_t>& buf, uint8 v) { buf.push_back(v); }
    void AppendU16(std::vector<uint8_t>& buf, uint16 v)
    {
        uint8 tmp[2];
        WriteUint16LE(tmp, v);
        buf.insert(buf.end(), tmp, tmp + 2);
    }
    void AppendU32(std::vector<uint8_t>& buf, uint32 v)
    {
        uint8 tmp[4];
        WriteUint32LE(tmp, v);
        buf.insert(buf.end(), tmp, tmp + 4);
    }
    void AppendU64(std::vector<uint8_t>& buf, uint64 v)
    {
        uint8 tmp[8];
        WriteUint64LE(tmp, v);
        buf.insert(buf.end(), tmp, tmp + 8);
    }

    std::atomic<uint64> g_TempManifestSeq{ 0 };
}

BEGIN(Engine)

PSOPrewarmManager::~PSOPrewarmManager()
{
    WaitForPrewarm();
}

std::filesystem::path PSOPrewarmManager::GetDefaultManifestPath()
{
    const auto& projectRoot = PlatformPath::GetProjectRoot();
    if (!projectRoot.empty())
        return projectRoot / ".bam" / "cache" / "pso_manifest.bin";

    std::error_code ec;
    const auto cwd = std::filesystem::current_path(ec);
    if (!ec && !cwd.empty())
        return cwd / ".bam" / "cache" / "pso_manifest.bin";

    return std::filesystem::path(".bam") / "cache" / "pso_manifest.bin";
}

PSOManifestEntry PSOPrewarmManager::BuildEntryFromDesc(const RHIPipelineDesc& desc, std::string_view debugName)
{
    PSOManifestEntry entry{};
    entry.ShaderHash = PSOPrewarmDetail::ComputeShaderHash(desc);
    entry.VertexLayoutHash = PSOPrewarmDetail::ComputeVertexLayoutHash(desc);
    entry.RenderTargetFormatHash = PSOPrewarmDetail::ComputeRenderTargetFormatHash(desc);

    entry.ColorAttachmentCount = (std::min)(desc.colorAttachmentCount, static_cast<uint32>(MAX_RENDER_TARGET_COUNT));
    for (uint32 i = 0; i < MAX_RENDER_TARGET_COUNT; ++i)
        entry.ColorAttachmentFormats[i] = static_cast<uint16>(desc.colorAttachmentFormats[i]);
    entry.DepthStencilAttachmentFormat = static_cast<uint16>(desc.depthStencilAttachmentFormat);

    entry.BlendState.Enable = desc.blendState.enable;
    entry.BlendState.EnableColorWriteMask = desc.blendState.enableColorWriteMask;
    entry.BlendState.SrcColor = static_cast<uint8>(desc.blendState.srcColor);
    entry.BlendState.DstColor = static_cast<uint8>(desc.blendState.dstColor);
    entry.BlendState.ColorBlendOp = static_cast<uint8>(desc.blendState.colorBlendOp);
    entry.BlendState.SrcAlpha = static_cast<uint8>(desc.blendState.srcAlpha);
    entry.BlendState.DstAlpha = static_cast<uint8>(desc.blendState.dstAlpha);
    entry.BlendState.AlphaBlendOp = static_cast<uint8>(desc.blendState.alphaBlendOp);
    entry.BlendState.ColorWriteMask = static_cast<uint8>(desc.blendState.colorWriteMask);

    entry.RasterState.PipelineType = static_cast<uint8>(desc.pipelineType);
    entry.RasterState.FillMode = static_cast<uint8>(desc.fillMode);
    entry.RasterState.CullMode = static_cast<uint8>(desc.cullMode);
    entry.RasterState.FrontFace = static_cast<uint8>(desc.frontFace);
    entry.RasterState.Topology = static_cast<uint8>(desc.topology);
    entry.RasterState.DepthClipEnable = desc.depthClipEnable;

    entry.DepthStencilState.DepthTestEnable = desc.depthStencilState.depthTestEnable;
    entry.DepthStencilState.DepthWriteEnable = desc.depthStencilState.depthWriteEnable;
    entry.DepthStencilState.DepthCompareOp = static_cast<uint8>(desc.depthStencilState.depthCompareOp);
    entry.DepthStencilState.StencilTestEnable = desc.depthStencilState.stencilTestEnable;
    entry.DepthStencilState.StencilReadMask = desc.depthStencilState.stencilReadMask;
    entry.DepthStencilState.StencilWriteMask = desc.depthStencilState.stencilWriteMask;
    entry.DepthStencilState.StencilFailOp = static_cast<uint8>(desc.depthStencilState.stencilFailOp);
    entry.DepthStencilState.StencilDepthFailOp = static_cast<uint8>(desc.depthStencilState.stencilDepthFailOp);
    entry.DepthStencilState.StencilPassOp = static_cast<uint8>(desc.depthStencilState.stencilPassOp);
    entry.DepthStencilState.StencilCompareOp = static_cast<uint8>(desc.depthStencilState.stencilCompareOp);

    if (!debugName.empty())
    {
        const size_t clampedLen = (std::min)(debugName.size(), static_cast<size_t>(PSOPrewarmDetail::kMaxDebugNameBytes));
        entry.DebugName.assign(debugName.data(), clampedLen);
    }

    entry.PipelineKey = PSOPrewarmDetail::ComputeCombinedPipelineKey(entry);
    return entry;
}

uint64 PSOPrewarmManager::RecordPipeline(const RHIPipelineDesc& desc, std::string_view debugName)
{
    PSOManifestEntry entry = BuildEntryFromDesc(desc, debugName);
    const uint64 key = entry.PipelineKey;
    std::lock_guard lock(m_EntriesMutex);
    auto& slot = m_Entries[key];
    slot.Entry = std::move(entry);
    slot.CachedDesc = desc;
    return key;
}

bool PSOPrewarmManager::RecordEntry(const PSOManifestEntry& entry)
{
    PSOManifestEntry normalized = entry;
    if (normalized.ColorAttachmentCount > MAX_RENDER_TARGET_COUNT)
        normalized.ColorAttachmentCount = MAX_RENDER_TARGET_COUNT;
    if (normalized.DebugName.size() > PSOPrewarmDetail::kMaxDebugNameBytes)
        normalized.DebugName.resize(PSOPrewarmDetail::kMaxDebugNameBytes);
    if (normalized.PipelineKey == 0)
        normalized.PipelineKey = PSOPrewarmDetail::ComputeCombinedPipelineKey(normalized);

    std::lock_guard lock(m_EntriesMutex);
    auto [it, inserted] = m_Entries.try_emplace(normalized.PipelineKey);
    it->second.Entry = std::move(normalized);
    return inserted;
}

size_t PSOPrewarmManager::GetRecordedCount() const
{
    std::lock_guard lock(m_EntriesMutex);
    return m_Entries.size();
}

std::vector<PSOManifestEntry> PSOPrewarmManager::GetEntries() const
{
    std::vector<PSOManifestEntry> entries;
    {
        std::lock_guard lock(m_EntriesMutex);
        entries.reserve(m_Entries.size());
        for (const auto& [key, slot] : m_Entries)
            entries.push_back(slot.Entry);
    }
    std::sort(entries.begin(), entries.end(), [](const PSOManifestEntry& a, const PSOManifestEntry& b)
    {
        return a.PipelineKey < b.PipelineKey;
    });
    return entries;
}

std::optional<PSOManifestEntry> PSOPrewarmManager::FindEntry(uint64 pipelineKey) const
{
    std::lock_guard lock(m_EntriesMutex);
    const auto it = m_Entries.find(pipelineKey);
    if (it == m_Entries.end())
        return std::nullopt;
    return it->second.Entry;
}

void PSOPrewarmManager::ClearEntries()
{
    WaitForPrewarm();
    std::lock_guard lock(m_EntriesMutex);
    m_Entries.clear();
}

EResult PSOPrewarmManager::SerializeManifest(std::vector<uint8_t>& outBytes) const
{
    outBytes.clear();
    const auto entries = GetEntries();
    if (entries.size() > PSOPrewarmDetail::kMaxManifestEntries)
        return EResult::OutOfMemory;

    std::vector<uint8_t> payload;
    payload.reserve(entries.size() * 96u);

    for (const auto& e : entries)
    {
        PSOPrewarmDetail::AppendU64(payload, e.PipelineKey);
        PSOPrewarmDetail::AppendU64(payload, e.ShaderHash);
        PSOPrewarmDetail::AppendU64(payload, e.VertexLayoutHash);
        PSOPrewarmDetail::AppendU64(payload, e.RenderTargetFormatHash);
        PSOPrewarmDetail::AppendU32(payload, e.ColorAttachmentCount);
        for (uint32 i = 0; i < MAX_RENDER_TARGET_COUNT; ++i)
            PSOPrewarmDetail::AppendU16(payload, e.ColorAttachmentFormats[i]);
        PSOPrewarmDetail::AppendU16(payload, e.DepthStencilAttachmentFormat);

        PSOPrewarmDetail::AppendU8(payload, e.BlendState.Enable ? 1u : 0u);
        PSOPrewarmDetail::AppendU8(payload, e.BlendState.EnableColorWriteMask ? 1u : 0u);
        PSOPrewarmDetail::AppendU8(payload, e.BlendState.SrcColor);
        PSOPrewarmDetail::AppendU8(payload, e.BlendState.DstColor);
        PSOPrewarmDetail::AppendU8(payload, e.BlendState.ColorBlendOp);
        PSOPrewarmDetail::AppendU8(payload, e.BlendState.SrcAlpha);
        PSOPrewarmDetail::AppendU8(payload, e.BlendState.DstAlpha);
        PSOPrewarmDetail::AppendU8(payload, e.BlendState.AlphaBlendOp);
        PSOPrewarmDetail::AppendU8(payload, e.BlendState.ColorWriteMask);

        PSOPrewarmDetail::AppendU8(payload, e.RasterState.PipelineType);
        PSOPrewarmDetail::AppendU8(payload, e.RasterState.FillMode);
        PSOPrewarmDetail::AppendU8(payload, e.RasterState.CullMode);
        PSOPrewarmDetail::AppendU8(payload, e.RasterState.FrontFace);
        PSOPrewarmDetail::AppendU8(payload, e.RasterState.Topology);
        PSOPrewarmDetail::AppendU8(payload, e.RasterState.DepthClipEnable ? 1u : 0u);

        PSOPrewarmDetail::AppendU8(payload, e.DepthStencilState.DepthTestEnable ? 1u : 0u);
        PSOPrewarmDetail::AppendU8(payload, e.DepthStencilState.DepthWriteEnable ? 1u : 0u);
        PSOPrewarmDetail::AppendU8(payload, e.DepthStencilState.DepthCompareOp);
        PSOPrewarmDetail::AppendU8(payload, e.DepthStencilState.StencilTestEnable ? 1u : 0u);
        PSOPrewarmDetail::AppendU8(payload, e.DepthStencilState.StencilReadMask);
        PSOPrewarmDetail::AppendU8(payload, e.DepthStencilState.StencilWriteMask);
        PSOPrewarmDetail::AppendU8(payload, e.DepthStencilState.StencilFailOp);
        PSOPrewarmDetail::AppendU8(payload, e.DepthStencilState.StencilDepthFailOp);
        PSOPrewarmDetail::AppendU8(payload, e.DepthStencilState.StencilPassOp);
        PSOPrewarmDetail::AppendU8(payload, e.DepthStencilState.StencilCompareOp);

        const uint16 nameLen = static_cast<uint16>((std::min)(e.DebugName.size(), static_cast<size_t>(PSOPrewarmDetail::kMaxDebugNameBytes)));
        PSOPrewarmDetail::AppendU16(payload, nameLen);
        if (nameLen > 0)
            payload.insert(payload.end(), e.DebugName.begin(), e.DebugName.begin() + nameLen);
    }

    const uint32 payloadCrc = BinaryDDC::ComputeCrc32(payload);
    outBytes.resize(PSO_MANIFEST_HEADER_SIZE + payload.size());
    WriteUint32LE(outBytes.data() + 0, PSO_MANIFEST_MAGIC);
    WriteUint32LE(outBytes.data() + 4, PSO_MANIFEST_VERSION);
    WriteUint32LE(outBytes.data() + 8, static_cast<uint32>(entries.size()));
    WriteUint32LE(outBytes.data() + 12, payloadCrc);
    if (!payload.empty())
        std::memcpy(outBytes.data() + PSO_MANIFEST_HEADER_SIZE, payload.data(), payload.size());

    return EResult::Success;
}

EResult PSOPrewarmManager::DeserializeManifest(std::span<const uint8_t> bytes, bool mergeExisting)
{
    if (bytes.size() < PSO_MANIFEST_HEADER_SIZE)
        return EResult::Fail;

    const uint32 magic = ReadUint32LE(bytes.data() + 0);
    const uint32 version = ReadUint32LE(bytes.data() + 4);
    const uint32 entryCount = ReadUint32LE(bytes.data() + 8);
    const uint32 expectedCrc = ReadUint32LE(bytes.data() + 12);

    if (magic != PSO_MANIFEST_MAGIC || version != PSO_MANIFEST_VERSION || entryCount > PSOPrewarmDetail::kMaxManifestEntries)
        return EResult::Fail;

    const std::span<const uint8_t> payload = bytes.subspan(PSO_MANIFEST_HEADER_SIZE);
    if (BinaryDDC::ComputeCrc32(payload) != expectedCrc)
        return EResult::Fail;

    constexpr size_t kFixedEntryBytes =
        8 + 8 + 8 + 8 + 4 + (MAX_RENDER_TARGET_COUNT * 2) + 2 + 9 + 6 + 10 + 2;

    std::vector<PSOManifestEntry> parsed;
    parsed.reserve(entryCount);

    size_t pos = 0;
    for (uint32 i = 0; i < entryCount; ++i)
    {
        if (pos + kFixedEntryBytes > payload.size())
            return EResult::Fail;

        const uint8* ptr = payload.data() + pos;
        PSOManifestEntry e{};
        e.PipelineKey = ReadUint64LE(ptr); ptr += 8;
        e.ShaderHash = ReadUint64LE(ptr); ptr += 8;
        e.VertexLayoutHash = ReadUint64LE(ptr); ptr += 8;
        e.RenderTargetFormatHash = ReadUint64LE(ptr); ptr += 8;
        e.ColorAttachmentCount = ReadUint32LE(ptr); ptr += 4;
        if (e.ColorAttachmentCount > MAX_RENDER_TARGET_COUNT)
            return EResult::Fail;
        for (uint32 rt = 0; rt < MAX_RENDER_TARGET_COUNT; ++rt)
        {
            e.ColorAttachmentFormats[rt] = ReadUint16LE(ptr);
            ptr += 2;
        }
        e.DepthStencilAttachmentFormat = ReadUint16LE(ptr); ptr += 2;

        e.BlendState.Enable = (*ptr++ != 0);
        e.BlendState.EnableColorWriteMask = (*ptr++ != 0);
        e.BlendState.SrcColor = *ptr++;
        e.BlendState.DstColor = *ptr++;
        e.BlendState.ColorBlendOp = *ptr++;
        e.BlendState.SrcAlpha = *ptr++;
        e.BlendState.DstAlpha = *ptr++;
        e.BlendState.AlphaBlendOp = *ptr++;
        e.BlendState.ColorWriteMask = *ptr++;

        e.RasterState.PipelineType = *ptr++;
        e.RasterState.FillMode = *ptr++;
        e.RasterState.CullMode = *ptr++;
        e.RasterState.FrontFace = *ptr++;
        e.RasterState.Topology = *ptr++;
        e.RasterState.DepthClipEnable = (*ptr++ != 0);

        e.DepthStencilState.DepthTestEnable = (*ptr++ != 0);
        e.DepthStencilState.DepthWriteEnable = (*ptr++ != 0);
        e.DepthStencilState.DepthCompareOp = *ptr++;
        e.DepthStencilState.StencilTestEnable = (*ptr++ != 0);
        e.DepthStencilState.StencilReadMask = *ptr++;
        e.DepthStencilState.StencilWriteMask = *ptr++;
        e.DepthStencilState.StencilFailOp = *ptr++;
        e.DepthStencilState.StencilDepthFailOp = *ptr++;
        e.DepthStencilState.StencilPassOp = *ptr++;
        e.DepthStencilState.StencilCompareOp = *ptr++;

        const uint16 nameLen = ReadUint16LE(ptr); ptr += 2;
        pos = static_cast<size_t>(ptr - payload.data());

        if (nameLen > PSOPrewarmDetail::kMaxDebugNameBytes || pos + nameLen > payload.size())
            return EResult::Fail;

        if (nameLen > 0)
        {
            e.DebugName.assign(reinterpret_cast<const char*>(payload.data() + pos), nameLen);
            pos += nameLen;
        }

        parsed.push_back(std::move(e));
    }

    if (pos != payload.size())
        return EResult::Fail;

    std::lock_guard lock(m_EntriesMutex);
    if (!mergeExisting)
        m_Entries.clear();
    for (auto& e : parsed)
    {
        auto [it, inserted] = m_Entries.try_emplace(e.PipelineKey);
        it->second.Entry = std::move(e);
    }
    return EResult::Success;
}

EResult PSOPrewarmManager::SaveManifest(const std::filesystem::path& path) const
{
    const std::filesystem::path targetPath = path.empty() ? GetDefaultManifestPath() : PlatformPath::ResolveUri(path);
    std::vector<uint8_t> bytes;
    const EResult serRes = SerializeManifest(bytes);
    if (serRes != EResult::Success)
        return serRes;

    std::error_code ec;
    if (targetPath.has_parent_path())
    {
        std::filesystem::create_directories(targetPath.parent_path(), ec);
        if (ec)
            return EResult::AccessDenied;
    }

    const uint64 seq = ++PSOPrewarmDetail::g_TempManifestSeq;
    auto tempPath = targetPath;
    tempPath += "." + std::to_string(seq) + ".tmp";

    {
        std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open())
            return EResult::AccessDenied;
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        if (!out.good())
        {
            out.close();
            std::filesystem::remove(tempPath, ec);
            return EResult::Fail;
        }
    }

    std::filesystem::rename(tempPath, targetPath, ec);
    if (ec)
    {
        std::error_code rmEc;
        std::filesystem::remove(targetPath, rmEc);
        ec.clear();
        std::filesystem::rename(tempPath, targetPath, ec);
        if (ec)
        {
            std::filesystem::remove(tempPath, rmEc);
            return EResult::Fail;
        }
    }

    return EResult::Success;
}

EResult PSOPrewarmManager::LoadManifest(const std::filesystem::path& path, bool mergeExisting)
{
    const std::filesystem::path targetPath = path.empty() ? GetDefaultManifestPath() : path;
    std::vector<uint8_t> bytes;
    const EResult readRes = PakMountManager::Get().ReadBytesWithFallback(targetPath, bytes);
    if (readRes != EResult::Success)
        return readRes;

    return DeserializeManifest(bytes, mergeExisting);
}

EResult PSOPrewarmManager::PrewarmManifest(
    PipelineManager* pipelineManager,
    RHI* rhi,
    bool asyncViaJobSystem,
    PipelineDescResolver descResolver,
    PrewarmCallback customCompiler)
{
    WaitForPrewarm();

    struct WorkItem
    {
        PSOManifestEntry Entry;
        std::optional<RHIPipelineDesc> CachedDesc;
    };

    std::vector<WorkItem> workItems;
    {
        std::lock_guard lock(m_EntriesMutex);
        workItems.reserve(m_Entries.size());
        for (const auto& [key, slot] : m_Entries)
            workItems.push_back({ slot.Entry, slot.CachedDesc });
    }

    std::sort(workItems.begin(), workItems.end(), [](const WorkItem& a, const WorkItem& b)
    {
        return a.Entry.PipelineKey < b.Entry.PipelineKey;
    });

    const uint32 total = static_cast<uint32>(workItems.size());
    m_TotalCount.store(total, std::memory_order_release);
    m_CompiledCount.store(0u, std::memory_order_release);
    m_FailedCount.store(0u, std::memory_order_release);

    if (total == 0u)
    {
        std::lock_guard stateLock(m_StateMutex);
        m_InProgress.store(false, std::memory_order_release);
        m_Complete.store(true, std::memory_order_release);
        m_CompleteCv.notify_all();
        return EResult::Success;
    }

    auto compileItem = [this, pipelineManager, rhi, descResolver, customCompiler](const WorkItem& item)
    {
        bool ok = false;
        try
        {
            if (customCompiler)
            {
                ok = customCompiler(item.Entry);
            }
            else if (pipelineManager != nullptr || rhi != nullptr)
            {
                RHIPipelineDesc desc{};
                bool hasDesc = false;
                if (item.CachedDesc.has_value())
                {
                    desc = *item.CachedDesc;
                    hasDesc = true;
                }
                else if (descResolver)
                {
                    hasDesc = descResolver(item.Entry, desc);
                }

                if (hasDesc)
                {
                    if (pipelineManager != nullptr)
                    {
                        ok = (pipelineManager->GetOrCreatePipeline(desc) != nullptr);
                    }
                    else if (rhi != nullptr)
                    {
                        RHIPipeline* pipeline = rhi->CreatePipeline(desc);
                        ok = (pipeline != nullptr);
                        Safe_Release(pipeline);
                    }
                }
                else
                {
                    // Metadata-only manifest entry without a live shader resolver: validate entry integrity.
                    ok = (item.Entry.PipelineKey != 0 && item.Entry.ColorAttachmentCount <= MAX_RENDER_TARGET_COUNT);
                }
            }
            else
            {
                // Headless validation prewarm path (no GPU device).
                ok = (item.Entry.PipelineKey != 0 && item.Entry.ColorAttachmentCount <= MAX_RENDER_TARGET_COUNT);
            }
        }
        catch (...)
        {
            ok = false;
        }

        if (ok)
            m_CompiledCount.fetch_add(1u, std::memory_order_acq_rel);
        else
            m_FailedCount.fetch_add(1u, std::memory_order_acq_rel);
    };

    if (!asyncViaJobSystem)
    {
        {
            std::lock_guard stateLock(m_StateMutex);
            m_InProgress.store(true, std::memory_order_release);
            m_Complete.store(false, std::memory_order_release);
        }
        for (const auto& item : workItems)
            compileItem(item);
        {
            std::lock_guard stateLock(m_StateMutex);
            m_InProgress.store(false, std::memory_order_release);
            m_Complete.store(true, std::memory_order_release);
            m_CompleteCv.notify_all();
        }
        return EResult::Success;
    }

    auto& jobs = JobSystem::Get();
    if (!jobs.IsInitialized())
        jobs.Initialize();

    {
        std::lock_guard stateLock(m_StateMutex);
        m_InProgress.store(true, std::memory_order_release);
        m_Complete.store(false, std::memory_order_release);
    }

    auto sharedItems = std::make_shared<std::vector<WorkItem>>(std::move(workItems));
    auto remaining = std::make_shared<std::atomic<uint32>>(total);

    for (uint32 i = 0; i < total; ++i)
    {
        jobs.Dispatch([this, sharedItems, remaining, compileItem, index = i]()
        {
            compileItem((*sharedItems)[index]);
            if (remaining->fetch_sub(1u, std::memory_order_acq_rel) == 1u)
            {
                std::lock_guard stateLock(m_StateMutex);
                m_InProgress.store(false, std::memory_order_release);
                m_Complete.store(true, std::memory_order_release);
                m_CompleteCv.notify_all();
            }
        });
    }

    return EResult::Success;
}

void PSOPrewarmManager::WaitForPrewarm()
{
    std::unique_lock lock(m_StateMutex);
    m_CompleteCv.wait(lock, [this]() { return !m_InProgress.load(std::memory_order_acquire); });
}

f32 PSOPrewarmManager::GetProgress() const noexcept
{
    const uint32 total = m_TotalCount.load(std::memory_order_acquire);
    if (total == 0u)
        return 1.0f;
    const uint32 done = m_CompiledCount.load(std::memory_order_acquire) + m_FailedCount.load(std::memory_order_acquire);
    const f32 ratio = static_cast<f32>(done) / static_cast<f32>(total);
    return (ratio > 1.0f) ? 1.0f : ratio;
}

END
