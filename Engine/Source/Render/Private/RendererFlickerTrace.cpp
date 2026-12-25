#include "Renderer.h"
#include "RHITexture.h"
#include "RHIBuffer.h"
#include "RenderPass.h"
#include "RenderTargetManager.h"
#include "PlatformPath.h"
#include "StringUtil.h"
#if defined(_WIN32)
#include "DirectX12RHI.h"
#endif
#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <chrono>

namespace Engine
{
namespace
{
constexpr uint32 TraceExtent = 8u, TracePitch = 256u, TraceTargetBytes = TraceExtent * TracePitch;
uint64 ShadowHash(const LightShadowData& d)
{
    uint64 h = 14695981039346656037ull;
    const auto add = [&h](const void* ptr, size_t n) {
        const auto* data = static_cast<const uint8*>(ptr);
        for (size_t i = 0; i < n; ++i) { h ^= data[i]; h *= 1099511628211ull; }
    };
    add(d.LightViewProjMatrices, sizeof(d.LightViewProjMatrices));
    add(&d.CascadeSplits, sizeof(d.CascadeSplits));
    add(&d.ShadowParams, sizeof(d.ShadowParams));
    return h;
}
uint64 AtlasID(RHITexture* texture)
{
    return texture ? static_cast<uint64>(reinterpret_cast<uintptr_t>(texture->GetNativeHandle())) : 0;
}
bool DecodePixel(const uint8* p, ETextureFormat format, vec4& color)
{
    switch (format)
    {
    case ETextureFormat::R8G8B8A8_UNORM:
    case ETextureFormat::R8G8B8A8_UNORM_SRGB: color = vec4(p[0], p[1], p[2], p[3]) / 255.f; return true;
    case ETextureFormat::B8G8R8A8_UNORM:
    case ETextureFormat::B8G8R8A8_UNORM_SRGB: color = vec4(p[2], p[1], p[0], p[3]) / 255.f; return true;
    case ETextureFormat::R16G16B16A16_FLOAT: { uint64 v; std::memcpy(&v,p,8); color = glm::unpackHalf4x16(v); return true; }
    case ETextureFormat::R32G32B32A32_FLOAT: { float v[4]; std::memcpy(v,p,16); color = vec4(v[0],v[1],v[2],v[3]); return true; }
    case ETextureFormat::R11G11B10_UFLOAT: { uint32 v; std::memcpy(&v,p,4); color = vec4(glm::unpackF2x11_1x10(v), 1.f); return true; }
    case ETextureFormat::R32_FLOAT: { float v; std::memcpy(&v,p,4); color = vec4(v,v,v,1.f); return true; }
    default: return false;
    }
}
uint32 PixelSize(ETextureFormat format)
{
    if (format == ETextureFormat::R16G16B16A16_FLOAT) return 8u;
    if (format == ETextureFormat::R32G32B32A32_FLOAT) return 16u;
    return 4u;
}
}

bool Renderer::StartFlickerTrace(uint32 frames, float x, float y, uint32 captureLevel)
{
#if BAM_SHIPPING
    return false;
#else
    if (!m_RHI || m_RHIType != ERHIType::DirectX12 || IsRenderThreadEnabled() || m_FlickerTraceActive ||
        captureLevel > 2u || frames == 0 || frames > 20000 || !std::isfinite(x) || !std::isfinite(y) || x < 0 || x > 1 || y < 0 || y > 1)
        return false;
    for (const auto& slot : m_FlickerTraceSlots) if (slot.pending) return false;
    const uint32 count = m_RHI->GetFrameResourceCount();
    if (!count || count > MAX_SWAPCHAIN_BUFFERS) return false;
    for (uint32 i = 0; i < count; ++i)
    {
        auto& slot = m_FlickerTraceSlots[i];
        if (!slot.buffer) slot.buffer = m_RHI->CreateBuffer(nullptr, TraceTargetBytes * 12u, 0, ERHIBufferType::Readback);
        if (!slot.buffer) return false;
    }
    m_FlickerTraceRow = {};
    m_FlickerTraceRows.clear();
    m_FlickerTraceRows.reserve(frames);
    m_FlickerTraceFrames = frames;
    m_FlickerTraceCaptured = 0;
    m_FlickerTraceX = x;
    m_FlickerTraceY = y;
    m_FlickerTraceCaptureLevel = captureLevel;
    m_FlickerTraceActive = true;
    return true;
#endif
}

void Renderer::BeginFlickerTraceFrame()
{
    if (!m_RHI) return;
    const uint32 index = m_RHI->GetFrameResourceIndex();
    if (index >= MAX_SWAPCHAIN_BUFFERS) return;
    auto& slot = m_FlickerTraceSlots[index];
    // BeginFrame already waited this exact swapchain slot's fence before resetting its resources.
    if (slot.pending)
    {
        auto row = slot.row;
        if (slot.submitted && row.copied)
        {
            const auto* bytes = static_cast<const uint8*>(slot.buffer->GetMappedPointer());
            const auto format = static_cast<ETextureFormat>(row.format);
            double sum = 0.0, red = 0.0, green = 0.0, blue = 0.0, alpha = 0.0;
            const auto expectedTag = float((row.expectedDebugMode & 0xffu) + 1u + 64u * ((row.expectedDebugMode >> 8u) & 1u)) / 128.f;
            if (bytes)
            {
                for (uint32 y = 0; y < TraceExtent; ++y)
                    for (uint32 x = 0; x < TraceExtent; ++x)
                    {
                        vec4 rgb{};
                        if (DecodePixel(bytes + y * TracePitch + x * PixelSize(format), format, rgb) &&
                            std::isfinite(rgb.x) && std::isfinite(rgb.y) && std::isfinite(rgb.z) && std::isfinite(rgb.w))
                        {
                            sum += static_cast<double>(glm::dot(vec3(rgb), vec3(0.2126f,0.7152f,0.0722f)));
                            red += rgb.r; green += rgb.g; blue += rgb.b; alpha += rgb.a;
                            if (std::abs(rgb.a - expectedTag) < 0.0001f) ++row.taggedPixels;
                            if (std::abs(rgb.r - rgb.g) > 0.0001f) ++row.unequalRGPixels;
                            ++row.finitePixels;
                        }
                    }
            }
            if (bytes && row.scatterCopied)
            {
                const auto scatterFormat = static_cast<ETextureFormat>(row.scatterFormat);
                double scatterAlpha = 0.0;
                for (uint32 y = 0; y < TraceExtent; ++y)
                    for (uint32 x = 0; x < TraceExtent; ++x)
                    {
                        vec4 rgba{};
                        if (!DecodePixel(bytes + TraceTargetBytes + y * TracePitch + x * PixelSize(scatterFormat),
                            scatterFormat, rgba) || !std::isfinite(rgba.a)) continue;
                        ++row.scatterFinitePixels;
                        scatterAlpha += rgba.a;
                        if (std::abs(rgba.a - expectedTag) < .0001f)
                        {
                            if (std::abs(rgba.g - .375f) < .0001f && std::abs(rgba.b - .875f) < .0001f)
                            {
                                if (std::abs(rgba.r - .125f) < .0001f) ++row.scatterTaggedPixels;
                                else if (std::abs(rgba.r - .25f) < .0001f) ++row.cameraWitnessMissingPixels;
                            }
                            if (std::abs(rgba.r - .9375f) < .0001f && std::isfinite(rgba.g) && std::isfinite(rgba.b))
                            {
                                vec4 color{};
                                if (DecodePixel(bytes + y * TracePitch + x * PixelSize(format), format, color) &&
                                    std::abs(color.r - .875f) < .0001f && std::isfinite(color.g) && std::isfinite(color.b) &&
                                    color.g >= 0.f && color.g < 1.f && color.b >= 0.f && color.b < 1.f &&
                                    rgba.g >= 0.f && rgba.g < 1.f && rgba.b >= 0.f && rgba.b < 1.f)
                                {
                                    ++row.gpuCBVMismatchPixels;
                                    row.gpuObservedLightingWord = uint32(std::lround(color.g * 256.f)) |
                                        (uint32(std::lround(color.b * 256.f)) << 8u) |
                                        (uint32(std::lround(rgba.g * 256.f)) << 16u) |
                                        (uint32(std::lround(rgba.b * 256.f)) << 24u);
                                }
                            }
                        }
                    }
                if (row.scatterFinitePixels) row.scatterMeanA = scatterAlpha / row.scatterFinitePixels;
            }
            if (row.finitePixels)
            {
                row.luma = sum / row.finitePixels;
                row.meanR = red / row.finitePixels;
                row.meanG = green / row.finitePixels;
                row.meanB = blue / row.finitePixels;
                row.meanA = alpha / row.finitePixels;
            }
        }
        else row.copied = false;
        if (slot.submitted && (row.drawCopied || row.drawScatterCopied))
        {
            const auto* bytes = static_cast<const uint8*>(slot.buffer->GetMappedPointer());
            const float expectedTag = float((row.expectedDebugMode & 0xffu) + 1u + 64u * ((row.expectedDebugMode >> 8u) & 1u)) / 128.f;
            const auto decodeDraw = [&](bool copied, uint32 rawFormat, uint32 earlyOffset, uint32 lateOffset,
                bool lateCopied, uint32 lateRawFormat, bool scatter, uint32& finite, uint32& tagged,
                uint32& compared, uint32& different)
            {
                if (!copied || !bytes) return;
                const bool sameTarget = (scatter ? row.drawScatter == row.copiedScatter : row.drawColor == row.copiedColor);
                const bool comparable = row.lightingDrawCount == 1u && sameTarget &&
                    row.drawRoiX == row.roiX && row.drawRoiY == row.roiY && lateCopied && rawFormat == lateRawFormat;
                const auto format = static_cast<ETextureFormat>(rawFormat);
                double red = 0.0, green = 0.0, blue = 0.0, alpha = 0.0;
                for (uint32 y = 0; y < TraceExtent; ++y)
                    for (uint32 x = 0; x < TraceExtent; ++x)
                    {
                        const uint32 offset = y * TracePitch + x * PixelSize(format);
                        vec4 value{};
                        if (!DecodePixel(bytes + earlyOffset + offset, format, value) ||
                            !std::isfinite(value.r) || !std::isfinite(value.g) || !std::isfinite(value.b) || !std::isfinite(value.a))
                            continue;
                        ++finite;
                        red += value.r; green += value.g; blue += value.b; alpha += value.a;
                        if (std::abs(value.a - expectedTag) < .0001f &&
                            (!scatter || (std::abs(value.r - .125f) < .0001f && std::abs(value.g - .375f) < .0001f &&
                                std::abs(value.b - .875f) < .0001f))) ++tagged;
                        if (comparable)
                        {
                            vec4 late{};
                            if (DecodePixel(bytes + lateOffset + offset, format, late) &&
                                std::isfinite(late.r) && std::isfinite(late.g) && std::isfinite(late.b) && std::isfinite(late.a))
                            {
                                ++compared;
                                if (std::memcmp(bytes + earlyOffset + offset, bytes + lateOffset + offset, PixelSize(format)) != 0)
                                    ++different;
                            }
                        }
                    }
                if (!scatter && finite)
                {
                    row.drawMeanR = red / finite; row.drawMeanG = green / finite;
                    row.drawMeanB = blue / finite; row.drawMeanA = alpha / finite;
                }
            };
            decodeDraw(row.drawCopied, row.drawFormat, TraceTargetBytes * 2u, 0u, row.copied, row.format, false,
                row.drawFinitePixels, row.drawTaggedPixels, row.drawEndComparedPixels, row.drawEndDifferentPixels);
            decodeDraw(row.drawScatterCopied, row.drawScatterFormat, TraceTargetBytes * 3u, TraceTargetBytes,
                row.scatterCopied, row.scatterFormat, true, row.drawScatterFinitePixels, row.drawScatterTaggedPixels,
                row.drawEndScatterComparedPixels, row.drawEndScatterDifferentPixels);
        }
        else { row.drawCopied = false; row.drawScatterCopied = false; }
        if (slot.submitted && row.preDrawCopied)
        {
            const auto* bytes = static_cast<const uint8*>(slot.buffer->GetMappedPointer());
            if (bytes)
            {
                const auto format = static_cast<ETextureFormat>(row.preDrawFormat);
                const uint32 pixelBytes = PixelSize(format);
                const bool comparePost = row.drawCopied && row.preDrawColor == row.drawColor &&
                    row.preDrawRoiX == row.drawRoiX && row.preDrawRoiY == row.drawRoiY &&
                    row.preDrawFormat == row.drawFormat;
                double red = 0.0, green = 0.0, blue = 0.0, alpha = 0.0;
                for (uint32 y = 0; y < TraceExtent; ++y)
                    for (uint32 x = 0; x < TraceExtent; ++x)
                    {
                        const uint32 offset = y * TracePitch + x * pixelBytes;
                        const uint8* prePtr = bytes + TraceTargetBytes * 11u + offset;
                        vec4 value{};
                        if (!DecodePixel(prePtr, format, value) ||
                            !std::isfinite(value.r) || !std::isfinite(value.g) || !std::isfinite(value.b) || !std::isfinite(value.a))
                            continue;
                        ++row.preDrawFinitePixels;
                        red += value.r; green += value.g; blue += value.b; alpha += value.a;
                        if (comparePost && std::memcmp(prePtr, bytes + TraceTargetBytes * 2u + offset, pixelBytes) == 0)
                            ++row.preDrawEqualsPostDrawPixels;
                    }
                if (row.preDrawFinitePixels)
                {
                    row.preDrawMeanR = red / row.preDrawFinitePixels;
                    row.preDrawMeanG = green / row.preDrawFinitePixels;
                    row.preDrawMeanB = blue / row.preDrawFinitePixels;
                    row.preDrawMeanA = alpha / row.preDrawFinitePixels;
                }
            }
            else row.preDrawCopied = false;
        }
        else row.preDrawCopied = false;
        if (slot.submitted && (row.inputCopyMask || row.bufferCopyMask))
        {
            const auto* bytes = static_cast<const uint8*>(slot.buffer->GetMappedPointer());
            if (bytes)
            {
                for (uint32 i = 0; i < 4u; ++i)
                {
                    if (!(row.inputCopyMask & (1u << i))) continue;
                    const auto format = static_cast<ETextureFormat>(row.inputFormat[i]);
                    uint64 hash = 14695981039346656037ull;
                    for (uint32 y = 0; y < TraceExtent; ++y)
                    {
                        const auto* line = bytes + TraceTargetBytes * (4u + i) + y * TracePitch;
                        for (uint32 k = 0; k < TraceExtent * PixelSize(format); ++k)
                        { hash ^= line[k]; hash *= 1099511628211ull; }
                        for (uint32 x = 0; x < TraceExtent; ++x)
                        {
                            vec4 value{};
                            if (!DecodePixel(line + x * PixelSize(format), format, value) ||
                                !std::isfinite(value.r) || !std::isfinite(value.g) || !std::isfinite(value.b) ||
                                !std::isfinite(value.a)) continue;
                            ++row.inputFinite[i];
                            for (uint32 c = 0; c < 4u; ++c) row.inputMean[i][c] += value[c];
                            // shading_flags.hlsli: UnpackShadingData stores the integer directly in float alpha.
                            if (i == 1u && value.a >= 0.f && value.a <= 65504.f &&
                                (static_cast<uint32>(value.a + .5f) & 0xfu) == 1u) ++row.inputUnlitPixels;
                        }
                    }
                    row.inputHash[i] = hash;
                    if (row.inputFinite[i])
                        for (auto& mean : row.inputMean[i]) mean /= row.inputFinite[i];
                }
                for (uint32 i = 0; i < 3u; ++i)
                {
                    if (!(row.bufferCopyMask & (1u << i))) continue;
                    const auto* data = bytes + TraceTargetBytes * (8u + i);
                    uint64 hash = 14695981039346656037ull;
                    for (uint32 k = 0; k < row.inputBufferSize[i]; ++k) { hash ^= data[k]; hash *= 1099511628211ull; }
                    row.gpuBufferHash[i] = hash;
                    if (i == 0u && row.inputBufferSize[i] >= offsetof(CameraBuffer, worldStampPadding) + 8u)
                    {
                        std::memcpy(&row.gpuCameraMagic, data + offsetof(CameraBuffer, worldStampPadding), 4);
                        std::memcpy(&row.gpuCameraWord, data + offsetof(CameraBuffer, worldStampPadding) + 4u, 4);
                    }
                    if (i == 1u && uint64(row.debugByteOffset) + 4u <= row.inputBufferSize[i])
                        std::memcpy(&row.gpuDebugWord, data + row.debugByteOffset, 4);
                    if (i == 2u) std::memcpy(&row.gpuLightCount, data, 4);
                }
            }
            else { row.inputCopyMask = 0; row.bufferCopyMask = 0; }
        }
        else { row.inputCopyMask = 0; row.bufferCopyMask = 0; }
        m_FlickerTraceRows.push_back(row);
        slot.pending = false; slot.submitted = false;
    }
    if (!m_FlickerTraceActive) return;
    m_FlickerTraceRow = {};
    m_FlickerTraceRow.frame = static_cast<uint64>(m_FlickerTraceCaptured) + 1;
    m_FlickerTraceRow.slot = index;
    m_FlickerTraceCascade = -1;
}

void Renderer::TraceShadowBatch(uint32 instances, bool skipped) noexcept
{
    if (m_FlickerTraceCascade < 0 || m_FlickerTraceCascade >= 3) return;
    const auto c = static_cast<uint32>(m_FlickerTraceCascade);
    if (skipped) ++m_FlickerTraceRow.skipped[c];
    else { ++m_FlickerTraceRow.batches[c]; m_FlickerTraceRow.instances[c] += instances; }
}

void Renderer::TraceShadowProducer(const RenderPass* pass, const ProducedShadowOutput& output, RHITexture* atlas)
{
    if (!m_FlickerTraceActive || !pass || pass->GetName() != L"Scene View_ShadowPass") return;
    m_FlickerTraceRow.producerOwner = output.CascadeLight;
    m_FlickerTraceRow.producerAtlas = AtlasID(atlas);
    m_FlickerTraceRow.producerMatrices = ShadowHash(output.Data);
}

void Renderer::TraceLightingInput(const RenderPass* pass, uint32 owner, const LightShadowData& shadow, RHITexture* atlas)
{
    if (!m_FlickerTraceActive || !pass || pass->GetName() != L"Scene View_LightingPass") return;
    m_FlickerTraceRow.owner = owner;
    m_FlickerTraceRow.consumerAtlas = AtlasID(atlas);
    m_FlickerTraceRow.consumerMatrices = ShadowHash(shadow);
    m_FlickerTraceRow.lightingSeen = true;
}

void Renderer::TraceLightingPreDraw(const RenderPass* pass)
{
    if (!m_FlickerTraceActive || m_FlickerTraceCaptureLevel == 0u || !pass ||
        pass->GetName() != L"Scene View_LightingPass") return;
    auto& row = m_FlickerTraceRow;
    if (row.preDrawCopied || pass->GetRenderTargetCount() != 2u || !pass->GetDepthStencilName().empty()) return;
#if defined(_WIN32)
    if (m_RHIType == ERHIType::DirectX12)
    {
        auto* dx = static_cast<DirectX12RHI*>(m_RHI);
        auto& slot = m_FlickerTraceSlots[row.slot];
        if (!slot.buffer || slot.pending) return;
        RHITexture* outputs[2]{};
        for (uint32 i = 0; i < 2u; ++i)
        {
            auto* target = RenderTargetManager::Get().GetRenderTarget(pass->GetRenderTargetName(i));
            outputs[i] = target ? target->GetTexture() : nullptr;
            if (!outputs[i] || outputs[i]->GetWidth() < TraceExtent || outputs[i]->GetHeight() < TraceExtent)
                return;
        }
        if (outputs[0]->GetWidth() != outputs[1]->GetWidth() || outputs[0]->GetHeight() != outputs[1]->GetHeight())
            return;
        const auto x = static_cast<uint32>(m_FlickerTraceX * (outputs[0]->GetWidth() - TraceExtent));
        const auto y = static_cast<uint32>(m_FlickerTraceY * (outputs[0]->GetHeight() - TraceExtent));
        row.preDrawRoiX = x; row.preDrawRoiY = y;
        row.preDrawColor = AtlasID(outputs[0]);
        row.preDrawFormat = static_cast<uint32>(outputs[0]->GetFormat());
        if (IsFailure(dx->BindRenderTargets(0u, nullptr, nullptr))) return;
        row.preDrawCopied = IsSuccess(dx->CopyDiagnosticColorRoi(outputs[0], slot.buffer, x, y, TraceTargetBytes * 11u, true));
        if (IsFailure(dx->BindRenderTargets(2u, outputs, nullptr)))
            ENGINE_LOG_ERROR("Lighting pre-draw diagnostic could not restore MRT bindings.");
    }
#endif
}

void Renderer::TraceLightingDraw(const RenderPass* pass, uint32 expectedMode, uint32 debugOffset, uint32 lightingSize)
{
    if (!m_FlickerTraceActive || !pass || pass->GetName() != L"Scene View_LightingPass") return;
    ++m_FlickerTraceRow.lightingDrawCount;
    m_FlickerTraceRow.expectedDebugMode = expectedMode;
#if defined(_WIN32)
    if (m_RHIType == ERHIType::DirectX12)
    {
        auto* dx = static_cast<DirectX12RHI*>(m_RHI);
        dx->GetDiagnosticShadowBinding(m_FlickerTraceRow.boundAtlas,
            m_FlickerTraceRow.tableAtlas, m_FlickerTraceRow.tableIndex, m_FlickerTraceRow.boundAtlasState);
        dx->ReadDiagnosticConstantBinding(3u, debugOffset, m_FlickerTraceRow.cpuDebugMode,
            m_FlickerTraceRow.cbvAddress, m_FlickerTraceRow.pipelineId);
        dx->GetDiagnosticColorBindings(m_FlickerTraceRow.boundColor, m_FlickerTraceRow.boundScatter);
        auto& row = m_FlickerTraceRow;
        if (m_FlickerTraceCaptureLevel == 0u || row.drawCopied || row.drawScatterCopied ||
            pass->GetRenderTargetCount() != 2u || !pass->GetDepthStencilName().empty()) return;
        auto& slot = m_FlickerTraceSlots[row.slot];
        if (!slot.buffer || slot.pending) return;
        RHITexture* outputs[2]{};
        for (uint32 i = 0; i < 2u; ++i)
        {
            auto* target = RenderTargetManager::Get().GetRenderTarget(pass->GetRenderTargetName(i));
            outputs[i] = target ? target->GetTexture() : nullptr;
            if (!outputs[i] || outputs[i]->GetWidth() < TraceExtent || outputs[i]->GetHeight() < TraceExtent)
                return;
        }
        if (AtlasID(outputs[0]) != row.boundColor || AtlasID(outputs[1]) != row.boundScatter ||
            outputs[0]->GetWidth() != outputs[1]->GetWidth() ||
            outputs[0]->GetHeight() != outputs[1]->GetHeight()) return;
        const auto x = static_cast<uint32>(m_FlickerTraceX * (outputs[0]->GetWidth() - TraceExtent));
        const auto y = static_cast<uint32>(m_FlickerTraceY * (outputs[0]->GetHeight() - TraceExtent));
        row.drawRoiX = x; row.drawRoiY = y;
        row.drawColor = AtlasID(outputs[0]); row.drawScatter = AtlasID(outputs[1]);
        row.drawFormat = static_cast<uint32>(outputs[0]->GetFormat());
        row.drawScatterFormat = static_cast<uint32>(outputs[1]->GetFormat());
        // Do not end/restart the logical pass (would clear attachments or mutate state).
        // Unbind OM, record only the readback copies with round-trip barriers, then restore OM.
        if (IsFailure(dx->BindRenderTargets(0u, nullptr, nullptr))) return;
        row.drawCopied = IsSuccess(dx->CopyDiagnosticColorRoi(outputs[0], slot.buffer, x, y, TraceTargetBytes * 2u, true));
        row.drawScatterCopied = IsSuccess(dx->CopyDiagnosticColorRoi(outputs[1], slot.buffer, x, y, TraceTargetBytes * 3u, true));
        if (m_FlickerTraceCaptureLevel == 2u)
        {
            // Snapshot the exact CPU-tracked t0..t3 SRVs, without altering shader code.
            for (uint32 i = 0; i < 4u; ++i)
            {
                auto* input = dx->GetDiagnosticBoundTexture(MAX_MATERIAL_TEXTURE_SLOTS + i);
                if (!input || input->GetWidth() != outputs[0]->GetWidth() ||
                    input->GetHeight() != outputs[0]->GetHeight()) continue;
                row.inputFormat[i] = static_cast<uint32>(input->GetFormat());
                row.inputNative[i] = AtlasID(input);
                if (IsSuccess(dx->CopyDiagnosticColorRoi(input, slot.buffer, x, y, TraceTargetBytes * (4u + i), true)))
                    row.inputCopyMask |= 1u << i;
            }
            row.debugByteOffset = debugOffset;
            row.inputBufferSize[0] = static_cast<uint32>(sizeof(CameraBuffer));
            row.inputBufferSize[1] = lightingSize;
            row.inputBufferSize[2] = 1024u; // header + first 12 complete GPULights
            for (uint32 i = 0; i < 3u; ++i)
            {
                if (row.inputBufferSize[i] > TraceTargetBytes) continue;
                const uint32 slotIndex = i == 1u ? 3u : 0u;
                if (IsSuccess(dx->CopyDiagnosticMappedBuffer(i == 2u, slotIndex, row.inputBufferSize[i],
                    slot.buffer, TraceTargetBytes * (8u + i), row.cpuBufferHash[i])))
                    row.bufferCopyMask |= 1u << i;
            }
        }
        if (IsFailure(dx->BindRenderTargets(2u, outputs, nullptr)))
            ENGINE_LOG_ERROR("Lighting draw diagnostic could not restore MRT bindings.");
    }
#endif
}

void Renderer::CaptureFlickerTraceRoi(const RenderPass* pass)
{
    if (!m_FlickerTraceActive || m_FlickerTraceRow.copied || !pass ||
        pass->GetName() != L"Scene View_LightingPass" || pass->GetRenderTargetCount() == 0) return;
    auto* target = RenderTargetManager::Get().GetRenderTarget(pass->GetRenderTargetName(0));
    auto* texture = target ? target->GetTexture() : nullptr;
    if (!texture || texture->GetWidth() < TraceExtent || texture->GetHeight() < TraceExtent) return;
    auto& row = m_FlickerTraceRow;
    auto& slot = m_FlickerTraceSlots[row.slot];
    if (!slot.buffer || slot.pending) return;
    const auto x = static_cast<uint32>(m_FlickerTraceX * (texture->GetWidth() - TraceExtent));
    const auto y = static_cast<uint32>(m_FlickerTraceY * (texture->GetHeight() - TraceExtent));
    row.roiX = x; row.roiY = y; row.format = static_cast<uint32>(texture->GetFormat());
    #if defined(_WIN32)
    auto* dx = static_cast<DirectX12RHI*>(m_RHI);
    row.copiedColor = AtlasID(texture);
    row.copied = IsSuccess(dx->CopyDiagnosticColorRoi(texture, slot.buffer, x, y));
    if (row.copied && pass->GetRenderTargetCount() > 1)
    {
        auto* scatterTarget = RenderTargetManager::Get().GetRenderTarget(pass->GetRenderTargetName(1));
        auto* scatter = scatterTarget ? scatterTarget->GetTexture() : nullptr;
        if (scatter && scatter->GetWidth() == texture->GetWidth() && scatter->GetHeight() == texture->GetHeight())
        {
            row.copiedScatter = AtlasID(scatter);
            row.scatterFormat = static_cast<uint32>(scatter->GetFormat());
            row.scatterCopied = IsSuccess(dx->CopyDiagnosticColorRoi(scatter, slot.buffer, x, y, TraceTargetBytes));
        }
    }
#endif
}

void Renderer::EndFlickerTraceFrame(bool submitted)
{
    if (!m_FlickerTraceActive || m_FlickerTraceRow.frame == 0) return;
    auto& slot = m_FlickerTraceSlots[m_FlickerTraceRow.slot];
    if (m_FlickerTraceRow.copied || m_FlickerTraceRow.preDrawCopied || m_FlickerTraceRow.drawCopied || m_FlickerTraceRow.drawScatterCopied || m_FlickerTraceRow.inputCopyMask || m_FlickerTraceRow.bufferCopyMask)
    {
        slot.row = m_FlickerTraceRow;
        slot.pending = true; slot.submitted = submitted;
    }
    else m_FlickerTraceRows.push_back(m_FlickerTraceRow);
    if (++m_FlickerTraceCaptured >= m_FlickerTraceFrames || !submitted) m_FlickerTraceActive = false;
}

std::string Renderer::FlickerTraceStatus() const
{
    if (IsRenderThreadEnabled()) return "Disable r.RenderThread before querying trace.";
    uint32 pending = 0;
    for (const auto& slot : m_FlickerTraceSlots) pending += slot.pending ? 1u : 0u;
    std::ostringstream msg;
    msg << "active=" << m_FlickerTraceActive << " captured=" << m_FlickerTraceCaptured
        << " / " << m_FlickerTraceFrames << " completed=" << m_FlickerTraceRows.size() << " pending=" << pending;
    return msg.str();
}

std::string Renderer::DumpFlickerTrace()
{
    if (IsRenderThreadEnabled() || m_FlickerTraceActive) return {};
    for (const auto& slot : m_FlickerTraceSlots) if (slot.pending) return {};
    if (m_FlickerTraceRows.empty()) return {};
    const auto folder = PlatformPath::GetProjectRoot() / "Saved" / "Captures";
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec) return {};
    const auto tick = std::chrono::system_clock::now().time_since_epoch().count();
    const auto path = folder / ("FlickerTrace_" + std::to_string(tick) + ".csv");
    std::ofstream out(path);
    if (!out) return {};
    out << "frame,slot,lightingSeen,producerOwner,consumerOwner,producerAtlas,consumerAtlas,producerMatrices,consumerMatrices,candidates0,candidates1,candidates2,batches0,batches1,batches2,instances0,instances1,instances2,skipped0,skipped1,skipped2,copied,roiX,roiY,format,finitePixels,luma,meanR,meanG,meanB,boundAtlas,tableAtlas,tableIndex,boundAtlasState,meanA,taggedPixels,unequalRGPixels,expectedDebugMode,cpuDebugMode,cbvAddress,pipelineId,boundColor,boundScatter,copiedColor,copiedScatter,scatterCopied,scatterFinitePixels,scatterMeanA,scatterTaggedPixels,gpuCBVMismatchPixels,cameraWitnessMissingPixels,gpuObservedLightingWord,lightingDrawCount,drawCopied,drawScatterCopied,drawFinitePixels,drawScatterFinitePixels,drawTaggedPixels,drawScatterTaggedPixels,drawMeanR,drawMeanG,drawMeanB,drawMeanA,drawEndComparedPixels,drawEndDifferentPixels,drawEndScatterComparedPixels,drawEndScatterDifferentPixels,inputCopyMask,bufferCopyMask,inputUnlitPixels,gpuDebugWord,gpuCameraMagic,gpuCameraWord,gpuLightCount";
    for (auto name : {"albedo", "normal", "pbr", "emission"})
        out << ',' << name << "Native," << name << "Hash," << name << "Finite," << name << "R," << name << "G," << name << "B," << name << "A";
    for (auto name : {"camera", "lighting", "lightList"})
        out << ',' << name << "CpuHash," << name << "GpuHash";
    out << ",preDrawCopied,preDrawFinitePixels,preDrawEqualsPostDrawPixels,preDrawMeanR,preDrawMeanG,preDrawMeanB,preDrawMeanA";
    out << '\n';
    std::sort(m_FlickerTraceRows.begin(),m_FlickerTraceRows.end(),[](const auto& a,const auto& b){return a.frame<b.frame;});
    out << std::setprecision(12);
    for (const auto& r : m_FlickerTraceRows)
    {
        out << r.frame << ',' << r.slot << ',' << r.lightingSeen << ',' << r.producerOwner << ',' << r.owner << ',' << r.producerAtlas << ',' << r.consumerAtlas << ',' << r.producerMatrices << ',' << r.consumerMatrices;
        for (auto v : r.candidates) out << ',' << v;
        for (auto v : r.batches) out << ',' << v;
        for (auto v : r.instances) out << ',' << v;
        for (auto v : r.skipped) out << ',' << v;
        out << ',' << r.copied << ',' << r.roiX << ',' << r.roiY << ',' << r.format << ',' << r.finitePixels << ',' << r.luma << ',' << r.meanR << ',' << r.meanG << ',' << r.meanB << ',' << r.boundAtlas << ',' << r.tableAtlas << ',' << r.tableIndex << ',' << r.boundAtlasState << ',' << r.meanA << ',' << r.taggedPixels << ',' << r.unequalRGPixels << ',' << r.expectedDebugMode << ',' << r.cpuDebugMode << ',' << r.cbvAddress << ',' << r.pipelineId << ',' << r.boundColor << ',' << r.boundScatter << ',' << r.copiedColor << ',' << r.copiedScatter << ',' << r.scatterCopied << ',' << r.scatterFinitePixels << ',' << r.scatterMeanA << ',' << r.scatterTaggedPixels << ',' << r.gpuCBVMismatchPixels << ',' << r.cameraWitnessMissingPixels << ',' << r.gpuObservedLightingWord
            << ',' << r.lightingDrawCount << ',' << r.drawCopied << ',' << r.drawScatterCopied << ',' << r.drawFinitePixels << ',' << r.drawScatterFinitePixels
            << ',' << r.drawTaggedPixels << ',' << r.drawScatterTaggedPixels << ',' << r.drawMeanR << ',' << r.drawMeanG
            << ',' << r.drawMeanB << ',' << r.drawMeanA << ',' << r.drawEndComparedPixels << ',' << r.drawEndDifferentPixels
            << ',' << r.drawEndScatterComparedPixels << ',' << r.drawEndScatterDifferentPixels
            << ',' << r.inputCopyMask << ',' << r.bufferCopyMask << ',' << r.inputUnlitPixels << ',' << r.gpuDebugWord
            << ',' << r.gpuCameraMagic << ',' << r.gpuCameraWord << ',' << r.gpuLightCount;
        for (uint32 i = 0; i < 4u; ++i)
        {
            out << ',' << r.inputNative[i] << ',' << r.inputHash[i] << ',' << r.inputFinite[i];
            for (auto mean : r.inputMean[i]) out << ',' << mean;
        }
        for (uint32 i = 0; i < 3u; ++i) out << ',' << r.cpuBufferHash[i] << ',' << r.gpuBufferHash[i];
        out << ',' << r.preDrawCopied << ',' << r.preDrawFinitePixels << ',' << r.preDrawEqualsPostDrawPixels
            << ',' << r.preDrawMeanR << ',' << r.preDrawMeanG << ',' << r.preDrawMeanB << ',' << r.preDrawMeanA;
        out << '\n';
    }
    out.close();
    return out.fail() ? std::string{} : PathToUtf8(path);
}

void Renderer::FreeFlickerTrace()
{
    m_FlickerTraceActive = false;
    for (auto& slot : m_FlickerTraceSlots)
    {
        Safe_Release(slot.buffer);
        slot = {};
    }
}
}
