#include "Renderer.h"
#include "RHI.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "ResourceManager.h"
#include "SamplerManager.h"
#include "Shader.h"
#include "PlatformPath.h"
#include <vector>

// 지형 ColorBake(WorldEnvironmentQualityPlan.md 3.2절). DX12 Compute로 굽고 버퍼 읽기로 CPU에 가져온다.

namespace
{
	// 한 프레임에 굽는 타일 수. shortcut: 측정 전 시작값, CB 측정 후 조정한다.
	constexpr Engine::uint32 MaxTerrainBakesPerFrame = 2;
	constexpr Engine::uint32 TerrainBakeGroupSize = 8; // terrainColorBakeCS numthreads
}

BEGIN(Engine)

bool Renderer::BakeTerrainColors(const std::vector<StaticDrawCommand>& commands)
{
	if (!m_RHI || m_TerrainColorBakeFailed || !m_RHI->GetCapabilities().SupportsCompute)
		return false;

	bool recorded = false;
	for (const auto& command : commands)
	{
		if (m_TerrainBakesThisFrame >= MaxTerrainBakesPerFrame) break;
		if (!command.heightfield || !command.heightfield->colorBake) continue;
		const auto& heightfield = *command.heightfield;
		auto& bake = *heightfield.colorBake;
		// 청크 드로우는 같은 상태를 공유한다. 이미 기록했거나 읽기를 기다리는 키는 건너뛴다.
		const uint64 requestedKey = bake.requestedKey.load(std::memory_order_acquire);
		if (requestedKey == 0 || requestedKey == bake.dispatchedKey || bake.inFlight) continue;
		if (!heightfield.heightmap || !heightfield.splatmap) continue;

		if (!m_TerrainColorBakePipeline)
		{
			// 시작 매니페스트에 없는 DX12 전용 Compute라 바이너리를 직접 등록한다(BuildSceneColorMips와 같다).
			ShaderDesc shaderDesc{};
			shaderDesc.Key = L"Resources/Shader/TerrainColorBakeCS";
			shaderDesc.dxilPath = (PlatformPath::GetEngineResourceRoot() / "Shader" / "bin" / "dxil" / "terrainColorBakeCS.cso").wstring();
			shaderDesc.Path = shaderDesc.dxilPath;
			shaderDesc.shaderType = EShaderType::Compute;
			auto& rm = ResourceManager::Get();
			m_TerrainColorBakeCS = rm.GetResourceHandle<Shader>(shaderDesc.Key);
			if (!m_TerrainColorBakeCS.Get())
				m_TerrainColorBakeCS = rm.LoadResource<Shader>(&shaderDesc);
			RHIPipelineDesc desc{};
			desc.pipelineType = EPipelineType::Compute;
			desc.computeShader = m_TerrainColorBakeCS.Get() ? m_TerrainColorBakeCS->GetRHIShader() : nullptr;
			m_TerrainColorBakePipeline = desc.computeShader ? m_RHI->CreatePipeline(desc) : nullptr;
			if (!m_TerrainColorBakePipeline)
			{
				// 한 번만 시도한다. 결과가 없으면 식생은 기존 레이어 평균색을 쓴다.
				ENGINE_LOG_ERROR("Terrain color bake compute shader is not loaded; foliage keeps layer average colors.");
				m_TerrainColorBakeFailed = true;
				return recorded;
			}
		}

		const uint32 axisCount = heightfield.heightmap->GetWidth();
		if (axisCount < 2 || heightfield.heightmap->GetHeight() != axisCount) continue;
		const uint32 count = axisCount * axisCount;
		if (bake.bufferAxisCount != axisCount)
		{
			const auto release = [](RHIBuffer* buffer) { Safe_Release(buffer); };
			bake.output.reset(m_RHI->CreateBuffer(nullptr, count * 4u, 4u, ERHIBufferType::Storage), release);
			bake.readback.reset(m_RHI->CreateBuffer(nullptr, count * 4u, 4u, ERHIBufferType::Readback), release);
			bake.bufferAxisCount = (bake.output && bake.readback) ? axisCount : 0u;
			if (bake.bufferAxisCount == 0)
			{
				ENGINE_LOG_ERROR("Failed to create terrain color bake buffers ({} vertices).", count);
				bake.dispatchedKey = requestedKey; // 같은 키로 매 프레임 다시 시도하지 않는다.
				continue;
			}
		}

		// 지형 드로우(RendererMeshes.cpp)와 같은 슬롯에 묶는다. 상수만 Compute가 읽는 b0, space3(slot 2)에 둔다.
		// DX12 Compute는 저장 버퍼 slot 0~2가 묶여 있으면 패스 SRV t6·t8·t9를 조명 버퍼 뷰로 채운다(ApplyShaderResources).
		// 그 자리가 지형 레이어 노멀 6·높이맵·스플랫이므로 비운다. 조명 패스가 매 프레임 다시 묶는다(GpuDrivenGeometry와 같다).
		for (uint32 slot = 0; slot < 3; ++slot)
			(void)m_RHI->BindStorageBuffer(nullptr, slot);
		RHISampler* sampler = SamplerManager::Get().GetDefaultSampler();
		bool ok = sampler && IsSuccess(m_RHI->BindPipeline(m_TerrainColorBakePipeline)) && IsSuccess(m_RHI->BindSampler(sampler)) &&
			IsSuccess(m_RHI->BindTexture(heightfield.heightmap.get(), TerrainHeightmapSlot)) &&
			IsSuccess(m_RHI->BindTexture(heightfield.splatmap.get(), TerrainSplatSlot)) &&
			IsSuccess(m_RHI->BindTexture(heightfield.splatmapExtra ? heightfield.splatmapExtra.get() : heightfield.splatmap.get(), TerrainSplatExtraSlot)) &&
			IsSuccess(m_RHI->BindTexture(heightfield.holeMask ? heightfield.holeMask.get() : heightfield.splatmap.get(), TerrainHoleMaskSlot));
		for (uint32 layer = 0; ok && layer < HeightfieldDrawData::MaxLayers; ++layer)
		{
			if (heightfield.layerTextures[layer])
				ok = IsSuccess(m_RHI->BindTextureSampler(heightfield.layerTextures[layer], sampler, 8 + layer));
			if (ok && heightfield.layerNormalTextures[layer])
				ok = IsSuccess(m_RHI->BindTexture(heightfield.layerNormalTextures[layer], TerrainLayerNormalBaseSlot + layer));
			if (ok && heightfield.layerOrmhTextures[layer])
				ok = IsSuccess(m_RHI->BindTexture(heightfield.layerOrmhTextures[layer], TerrainLayerOrmhBaseSlot + layer));
		}

		// terrainLayers.hlsli의 TerrainObjectData와 같은 배치(RendererMeshes.cpp와 같다).
		struct TerrainObjectData
		{
			SceneUBO object;
			vec4 layerTiling[2];
			vec4 layerTint[HeightfieldDrawData::MaxLayers];
			vec4 layerPbrParams[HeightfieldDrawData::MaxLayers];
			vec4 terrainShadingParams;
			vec4 terrainShadingExtra;
		};
		static_assert(sizeof(TerrainObjectData) == 416);
		TerrainObjectData objectData{};
		objectData.object.worldMatrix = command.worldMatrix;
		objectData.object.heightfieldData = vec4(heightfield.maxHeight, heightfield.cellSpacing.x, heightfield.cellSpacing.y, 0.0f);
		for (uint32 layer = 0; layer < HeightfieldDrawData::MaxLayers; ++layer)
		{
			objectData.layerTiling[layer / 4][layer % 4] = heightfield.layerTiling[layer];
			objectData.layerTint[layer] = heightfield.layerTints[layer];
			objectData.layerPbrParams[layer] = heightfield.layerPbrParams[layer];
		}
		objectData.terrainShadingParams = heightfield.shadingParams;
		objectData.terrainShadingExtra = heightfield.shadingExtra;

		const uint32 groups = (axisCount + TerrainBakeGroupSize - 1) / TerrainBakeGroupSize;
		if (ok) ok = IsSuccess(m_RHI->BindConstantBuffer(&objectData, sizeof(objectData), 2));
		if (ok) ok = IsSuccess(m_RHI->BindComputeStorageBuffer(bake.output.get(), 0));
		if (ok) ok = IsSuccess(m_RHI->Dispatch(groups, groups, 1));
		if (ok) ok = IsSuccess(m_RHI->TransitionStorageBufferToCopySource(bake.output.get()));
		if (ok) ok = IsSuccess(m_RHI->CopyBufferToReadback(bake.output.get(), bake.readback.get(), count * 4u));
		m_RHI->InvalidatePipelineBinding(m_TerrainColorBakePipeline);
		recorded = true;

		// 실패해도 같은 키로 다시 시도하지 않는다. 입력이 바뀌면 새 키로 다시 굽는다.
		bake.dispatchedKey = requestedKey;
		++m_TerrainBakesThisFrame;
		if (!ok)
		{
			ENGINE_LOG_ERROR("Terrain color bake dispatch failed.");
			continue;
		}
		bake.inFlight = true;
		m_PendingTerrainColorBakes.push_back({ heightfield.colorBake, requestedKey, m_TerrainBakeFrame, m_RHI->GetFrameResourceIndex() });
	}
	return recorded;
}

void Renderer::CompleteTerrainColorBakes()
{
	++m_TerrainBakeFrame;
	m_TerrainBakesThisFrame = 0;
	if (!m_RHI) return;

	const uint32 slot = m_RHI->GetFrameResourceIndex();
	std::erase_if(m_PendingTerrainColorBakes, [&](const PendingTerrainColorBake& pending)
		{
			auto bake = pending.bake.lock();
			if (!bake) return true; // 타일이 내려갔다.
			// 같은 프레임 슬롯을 다시 기록하는 지금은 그 슬롯의 GPU 작업이 끝났다(RHI::BeginFrame이 펜스를 기다린다).
			if (pending.frame >= m_TerrainBakeFrame || pending.frameSlot != slot) return false;
			bake->inFlight = false;
			const uint32 axisCount = bake->bufferAxisCount;
			const auto* data = bake->readback ? static_cast<const uint32*>(bake->readback->GetMappedPointer()) : nullptr;
			if (!data || axisCount == 0) return true;

			bake->pixels.assign(data, data + static_cast<std::size_t>(axisCount) * axisCount);
			bake->axisCount = axisCount;
			bake->completedKey = pending.key;
			const uint64 completedGen = bake->generation.fetch_add(1u, std::memory_order_release) + 1u;
			// 소비처가 생기기 전 확인용: 타일마다 첫 결과의 평균색(sRGB 0~255)을 한 번 남긴다.
			if (completedGen == 1u)
			{
				uint64 sum[4] = {};
				for (const uint32 pixel : bake->pixels)
					for (uint32 channel = 0; channel < 4; ++channel) sum[channel] += (pixel >> (channel * 8u)) & 0xFFu;
				const uint64 n = bake->pixels.size();
				ENGINE_LOG_INFO("Terrain color bake ready: {}x{}, average sRGB ({}, {}, {}), solid {}/255.",
					axisCount, axisCount, sum[0] / n, sum[1] / n, sum[2] / n, sum[3] / n);
			}
			return true;
		});
}

END
