#pragma once

#include "LightManager.h"
#include "EngineServiceSlot.h"
#include "ComponentEnable.h"
#include "Light.h"
#include "RHIBuffer.h"
#include "RHI.h"
#include "SceneManager.h"
#include "Scene.h"
#include "SceneEnvironment.h"
#include "LightComponent.h"
#include "ResourceManager.h"
#include "Shader.h"
#include "RHIPipeline.h"
#include "RHITexture.h"
#include "RenderDomainHooks.h"
#include "RenderSceneSnapshot.h"

namespace { Engine::EngineServiceSlot<LightManager> s_LightManagerSlot; }

LightManager* LightManager::CreateInstance(void* arg)
{
	auto* instance = new LightManager();
	if (IsFailure(instance->Initialize(arg)))
	{
		delete instance;
		return nullptr;
	}
	return instance;
}
void LightManager::BindActiveInstance(LightManager* instance) noexcept { s_LightManagerSlot.Bind(instance); }
void LightManager::UnbindActiveInstance(LightManager* instance) noexcept { s_LightManagerSlot.Unbind(instance); }
LightManager* LightManager::Create(void* arg) { return s_LightManagerSlot.CreateOrGetActive([arg]() { return CreateInstance(arg); }); }
LightManager& LightManager::Get() { return s_LightManagerSlot.GetRequired(); }
int32_t LightManager::Destroy() { return s_LightManagerSlot.DestroyActive(); }
bool LightManager::IsCreated() noexcept { return s_LightManagerSlot.IsBound(); }
#pragma region Constructor&Destructor
EResult LightManager::Initialize(void* arg)
{
	if (!arg) return EResult::InvalidArgument;
	CAST_DESC
	if (!desc->RHI) return EResult::InvalidArgument;
	m_RHI = desc->RHI;
	Safe_AddRef(m_RHI);

	if (IsFailure(EnsureBuffer()))
	{
		Free();
		return EResult::Fail;
	}		

	return EResult::Success;
}

void LightManager::Free()
{
	Base::Free();

	for (auto& buffer : m_LightBuffers)
		Safe_Release(buffer);

	Safe_Release(m_TileLightGridBuffer);
	Safe_Release(m_TileLightIndexBuffer);
	Safe_Release(m_TiledCullingPipeline);

	Safe_Release(m_RHI);
}
#pragma endregion

#pragma region Loop
void LightManager::Update(f32 dt)
{
	(void)dt;

	for (auto& dirty : m_BufferDirty)
		dirty = true;
}
#pragma endregion

#pragma region GPU
EResult LightManager::Bind(uint32 slot)
{
	if (IsFailure(EnsureBuffer())) return EResult::Fail;

	const uint32 frameIndex = m_RHI->GetFrameResourceIndex();
	if (m_BufferDirty[frameIndex] && IsFailure(UpdateLightBuffer()))
		return EResult::Fail;

	return m_RHI->BindStorageBuffer(m_LightBuffers[frameIndex], slot);
}

uint32 LightManager::GetAtmosphereSunIndex(const Scene* scene) const
{
	const auto& indices = m_AtmosphereSunIndices[m_RHI->GetFrameResourceIndex()];
	const auto found = indices.find(scene);
	return found != indices.end() ? found->second : INVALID_SHADOW_LIGHT;
}

LightManager::LightBufferDiagnosticSnapshot LightManager::InspectLightingBuffer(const Scene* activeScene, uint32 maxLights) const
{
	LightBufferDiagnosticSnapshot snap{};
	if (!m_RHI)
		return snap;

	const uint32 slotCount = std::clamp<uint32>(m_RHI->GetFrameResourceCount(), 1u, MAX_SWAPCHAIN_BUFFERS);
	const uint32 activeSlot = std::min<uint32>(m_RHI->GetFrameResourceIndex(), slotCount - 1u);
	snap.ActiveSlotIndex = activeSlot;
	snap.FrameResourceCount = slotCount;
	snap.DirectionalShadowOwner = m_ShadowLights.CascadeLight;
	snap.SpotShadowOwner = m_ShadowLights.SpotLight;
	snap.PointShadowOwner = m_ShadowLights.PointLight;
	snap.AtmosphereSunIndex = activeScene ? GetAtmosphereSunIndex(activeScene) : INVALID_SHADOW_LIGHT;
	snap.HasSkyLight = m_HasSkyLight;
	for (const auto& sl : m_ShadowLights.Lights)
	{
		if (sl.RaytracedRequested)
			snap.RaytracedShadowCandidates.push_back(sl.LightIndex);
	}

	const auto isVec3Finite = [](const vec3& v) noexcept
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	};

	snap.Slots.reserve(slotCount);
	for (uint32 s = 0; s < slotCount; ++s)
	{
		LightBufferSlotDiagnostic slotDiag{};
		slotDiag.SlotIndex = s;
		slotDiag.Dirty = m_BufferDirty[s];
		RHIBuffer* buf = m_LightBuffers[s];
		slotDiag.BufferAllocated = (buf != nullptr);
		const void* mapped = buf ? buf->GetMappedPointer() : nullptr;
		slotDiag.MappedReadable = (mapped != nullptr && buf->GetSize() >= sizeof(LightBufferHeader));
		if (slotDiag.MappedReadable)
		{
			LightBufferHeader hdr{};
			std::memcpy(&hdr, mapped, sizeof(hdr));
			slotDiag.NumLights = hdr.NumLights;
			slotDiag.Padding[0] = hdr.Padding[0];
			slotDiag.Padding[1] = hdr.Padding[1];
			slotDiag.Padding[2] = hdr.Padding[2];
			const bool countValid = hdr.NumLights <= MAX_LIGHTS &&
				buf->GetSize() >= sizeof(LightBufferHeader) + static_cast<uint32>(sizeof(GPULight)) * hdr.NumLights;
			const bool padZero = (hdr.Padding[0] == 0u && hdr.Padding[1] == 0u && hdr.Padding[2] == 0u);

			bool finiteOk = true;
			if (countValid)
			{
				const auto* lightsPtr = reinterpret_cast<const GPULight*>(static_cast<const uint8*>(mapped) + sizeof(LightBufferHeader));
				for (uint32 i = 0; i < hdr.NumLights; ++i)
				{
					const GPULight& gl = lightsPtr[i];
					if (!isVec3Finite(gl.Position) || !std::isfinite(gl.Intensity) ||
						!isVec3Finite(gl.Direction) || !std::isfinite(gl.Range) ||
						!isVec3Finite(gl.Color) || !std::isfinite(gl.ShadowStrength) ||
						!std::isfinite(gl.SourceSize))
					{
						finiteOk = false;
						break;
					}
				}

				if (s == activeSlot)
				{
					const uint32 inspectCount = std::min<uint32>(hdr.NumLights, maxLights);
					snap.ActiveLights.reserve(inspectCount);
					for (uint32 i = 0; i < inspectCount; ++i)
					{
						const GPULight& gl = lightsPtr[i];
						LightBufferEntryDiagnostic entry{};
						entry.Index = i;
						entry.TypeCode = (gl.PackedFlags >> 24u) & 0x3u;
						entry.Intensity = gl.Intensity;
						entry.Range = gl.Range;
						entry.Position = gl.Position;
						entry.Direction = gl.Direction;
						entry.Color = gl.Color;
						entry.CastShadow = (gl.PackedFlags & 0x1u) != 0u;
						entry.UseInDeferred = (gl.PackedFlags & 0x4u) != 0u;
						snap.ActiveLights.push_back(entry);
					}
				}
			}

			slotDiag.AllLightsFinite = finiteOk;
			slotDiag.HeaderValid = countValid && padZero && finiteOk;
			if (s == activeSlot)
			{
				snap.ActiveLightCount = hdr.NumLights;
				snap.ActiveHeaderValid = slotDiag.HeaderValid;
				snap.ActivePaddingZero = padZero;
			}
		}
		snap.Slots.push_back(slotDiag);
	}
	return snap;
}

EResult LightManager::UpdateLightBuffer(Scene* targetScene)
{
	if (IsFailure(EnsureBuffer())) return EResult::Fail;
	const uint32 frameIndex = m_RHI->GetFrameResourceIndex();
	auto& atmosphereSunIndices = m_AtmosphereSunIndices[frameIndex];
	atmosphereSunIndices.clear();
	constexpr uint32 headerSize = sizeof(LightBufferHeader);
	const uint32 totalSize = headerSize + static_cast<uint32>(sizeof(GPULight)) * MAX_LIGHTS;
	std::vector<uint8> data(totalSize, 0);
	auto* header = reinterpret_cast<LightBufferHeader*>(data.data());
	auto* gpuLights = reinterpret_cast<GPULight*>(data.data() + headerSize);
	uint32 currentLightIndex = 0;
	m_DirectionalShadow.reset();
	m_ShadowLights = {};
	m_HasSpotShadow = false;
	m_HasPointShadow = false;
	m_HasSkyLight = false;
	m_SpotShadowParams = vec4(0.0f);
	m_PointShadowParams = vec4(0.0f);
	std::vector<Scene*> scenesToQuery;
	if (targetScene)
	{
		scenesToQuery.push_back(targetScene);
	}
	else if (SceneManager::IsCreated())
	{
		scenesToQuery = SceneManager::Get().GetActiveScenes();
	}
	for (Scene* scene : scenesToQuery)
	{
		if (!scene) continue;
		const auto atmosphereSun = ReadSceneCelestialLighting(scene->GetRegistry()).Sun;
		auto view = scene->GetRegistry().view<LightComponent>();
		for (const auto entity : view)
		{
			if (currentLightIndex >= MAX_LIGHTS) break;
			const auto& light = view.get<LightComponent>(entity);
			if (!IsComponentEnabled(scene->GetRegistry(), entity, light)) continue;
			const auto optGpuLight = light.GetGPULightDesc();
			if (!optGpuLight.has_value()) continue;

			const uint32 lightIndex = currentLightIndex++;
			gpuLights[lightIndex] = optGpuLight.value();
			if (light.LightType == ELightType::Sky && (optGpuLight->PackedFlags & static_cast<uint32>(ELightFlags::UseInDeferredRendering)) != 0u)
				m_HasSkyLight = true;
			if (entity == atmosphereSun)
				atmosphereSunIndices.emplace(scene, lightIndex);
			AddShadowLight(m_ShadowLights, light, *optGpuLight, lightIndex);
			if (lightIndex == m_ShadowLights.CascadeLight)
			{
				m_DirectionalShadow = light.GetDirectionalShadowSettings();
			}
			else if (lightIndex == m_ShadowLights.SpotLight)
			{
				if (auto optCam = light.GetSpotShadowCameraBuffer())
				{
					m_SpotShadowCameraBuffer = optCam.value();
					m_SpotShadowViewProj = optCam.value().viewProjMatrix;
					m_SpotShadowParams = light.GetShadowParams();
					m_HasSpotShadow = true;
				}
			}
			else if (lightIndex == m_ShadowLights.PointLight)
			{
				bool allFacesCollected = true;
				for (uint32 f = 0; f < 6; ++f)
				{
					if (auto optCam = light.GetPointShadowCameraBuffer(f))
					{
						m_PointShadowCameraBuffers[f] = optCam.value();
					}
					else
					{
						allFacesCollected = false;
						break;
					}
				}
				if (allFacesCollected)
				{
					m_PointShadowParams = vec4(light.ShadowBias, light.ShadowSlopeBias, light.ShadowNormalBias, 1.0f);
					m_HasPointShadow = true;
				}
			}
		}
	}

	for (Scene* scene : scenesToQuery)
	{
		if (currentLightIndex >= MAX_LIGHTS) break;
		if (!scene) continue;

		auto remaining = std::span<GPULight>{ gpuLights + currentLightIndex, MAX_LIGHTS - currentLightIndex };
		if (const auto& vfxHooks = RenderDomainHooks::GetVFXHooks(); vfxHooks.CollectFlashLights)
			currentLightIndex += vfxHooks.CollectFlashLights(*scene, remaining);
	}

	header->NumLights = currentLightIndex;
	m_LightBuffers[frameIndex]->SetData(data.data(), totalSize);
	m_BufferDirty[frameIndex] = false;
	return EResult::Success;
}

EResult LightManager::UpdateLightBufferFromSnapshot(const RenderSceneSnapshot& snapshot)
{
	if (IsFailure(EnsureBuffer())) return EResult::Fail;
	const uint32 frameIndex = m_RHI->GetFrameResourceIndex();
	auto& atmosphereSunIndices = m_AtmosphereSunIndices[frameIndex];
	atmosphereSunIndices.clear();

	constexpr uint32 headerSize = sizeof(LightBufferHeader);
	const uint32 totalSize = headerSize + static_cast<uint32>(sizeof(GPULight)) * MAX_LIGHTS;
	std::vector<uint8> data(totalSize, 0);
	auto* header = reinterpret_cast<LightBufferHeader*>(data.data());
	auto* gpuLights = reinterpret_cast<GPULight*>(data.data() + headerSize);
	uint32 currentLightIndex = 0u;

	m_DirectionalShadow.reset();
	m_ShadowLights = {};
	m_HasSpotShadow = false;
	m_HasPointShadow = false;
	m_HasSkyLight = false;
	m_SpotShadowParams = vec4(0.0f);
	m_PointShadowParams = vec4(0.0f);

	const uint32 requiredShadowFlags = static_cast<uint32>(ELightFlags::CastShadows | ELightFlags::UseInDeferredRendering);

	for (const SnapshotLightItem& item : snapshot.Lights)
	{
		if (currentLightIndex >= MAX_LIGHTS) break;
		if (!item.HasValidGpuDesc) continue;

		const uint32 lightIndex = currentLightIndex++;
		gpuLights[lightIndex] = item.GpuLight;

		if (item.IsFlashLight)
			continue;

		if (item.Type == ELightType::Sky &&
			(item.GpuLight.PackedFlags & static_cast<uint32>(ELightFlags::UseInDeferredRendering)) != 0u)
		{
			m_HasSkyLight = true;
		}
		if (item.IsAtmosphereSun && item.SceneKey)
		{
			atmosphereSunIndices.emplace(item.SceneKey, lightIndex);
		}

		if ((item.GpuLight.PackedFlags & requiredShadowFlags) == requiredShadowFlags)
		{
			uint32* owner = nullptr;
			switch (item.Type)
			{
			case ELightType::Directional: owner = &m_ShadowLights.CascadeLight; break;
			case ELightType::Spot: owner = &m_ShadowLights.SpotLight; break;
			case ELightType::Point: owner = &m_ShadowLights.PointLight; break;
			default: break;
			}
			if (owner)
			{
				if (*owner == INVALID_SHADOW_LIGHT)
				{
					*owner = lightIndex;
					if (item.Type == ELightType::Point)
						m_ShadowLights.PointShadowPosRange = vec4(item.GpuLight.Position, glm::max(item.GpuLight.Range, 0.1f));
				}
				m_ShadowLights.Lights.push_back({ lightIndex, item.RaytracedShadow, item.GpuLight.SourceSize });
			}
		}

		if (lightIndex == m_ShadowLights.CascadeLight && item.DirectionalShadow.has_value())
		{
			m_DirectionalShadow = item.DirectionalShadow;
		}
		else if (lightIndex == m_ShadowLights.SpotLight && item.SpotShadowCamera.has_value())
		{
			m_SpotShadowCameraBuffer = *item.SpotShadowCamera;
			m_SpotShadowViewProj = item.SpotShadowCamera->viewProjMatrix;
			m_SpotShadowParams = item.SpotShadowParams;
			m_HasSpotShadow = true;
		}
		else if (lightIndex == m_ShadowLights.PointLight && item.HasPointShadow)
		{
			for (uint32 f = 0u; f < 6u; ++f)
				m_PointShadowCameraBuffers[f] = item.PointShadowCameras[f];
			m_PointShadowParams = item.PointShadowParams;
			m_HasPointShadow = true;
		}
	}

	header->NumLights = currentLightIndex;
	m_LightBuffers[frameIndex]->SetData(data.data(), totalSize);
	m_BufferDirty[frameIndex] = false;
	return EResult::Success;
}
void LightManager::AddShadowLight(ShadowLightSet& set, const LightComponent& light, const GPULight& gpuLight, uint32 lightIndex)
{
	// CastShadows는 그림자 설정이 유효할 때만 GPU 플래그에 남는다(LightSystem).
	const uint32 required = static_cast<uint32>(ELightFlags::CastShadows | ELightFlags::UseInDeferredRendering);
	if ((gpuLight.PackedFlags & required) != required) return;

	uint32* owner = nullptr;
	switch (light.LightType)
	{
	case ELightType::Directional: owner = &set.CascadeLight; break;
	case ELightType::Spot: owner = &set.SpotLight; break;
	case ELightType::Point: owner = &set.PointLight; break;
	default: return;
	}
	if (*owner == INVALID_SHADOW_LIGHT)
	{
		*owner = lightIndex;
		if (light.LightType == ELightType::Point)
			set.PointShadowPosRange = vec4(gpuLight.Position, glm::max(gpuLight.Range, 0.1f));
	}
	set.Lights.push_back({ lightIndex, light.RaytracedShadow, gpuLight.SourceSize });
}

ShadowLightSet LightManager::CollectShadowLights(std::span<Scene* const> scenes)
{
	ShadowLightSet set;
	uint32 lightIndex = 0;
	for (Scene* scene : scenes)
	{
		if (!scene) continue;
		const auto& world = scene->GetRegistry();
		auto view = world.view<const LightComponent>();
		for (const auto entity : view)
		{
			if (lightIndex >= MAX_LIGHTS) break;
			const auto& light = view.get<const LightComponent>(entity);
			if (!IsComponentEnabled(world, entity, light)) continue;
			const auto gpuLight = light.GetGPULightDesc();
			if (gpuLight) AddShadowLight(set, light, *gpuLight, lightIndex++);
		}
	}
	return set;
}

EResult LightManager::EnsureBuffer()
{
	if (!m_RHI) return EResult::Fail;

	const uint32 frameCount = m_RHI->GetFrameResourceCount();
	const uint32 frameIndex = m_RHI->GetFrameResourceIndex();
	if (frameCount == 0 || frameCount > MAX_SWAPCHAIN_BUFFERS || frameIndex >= frameCount)
		return EResult::Fail;

	const uint32 totalSize = static_cast<uint32>(sizeof(LightBufferHeader) + sizeof(GPULight) * MAX_LIGHTS);
	for (uint32 i = 0; i < MAX_SWAPCHAIN_BUFFERS; ++i)
	{
		if (!m_LightBuffers[i])
		{
			std::vector<uint8> zeros(totalSize, 0);
			m_LightBuffers[i] = m_RHI->CreateBuffer(zeros.data(), totalSize, sizeof(GPULight), ERHIBufferType::Structured);
			if (!m_LightBuffers[i]) return EResult::Fail;
		}
	}
	return EResult::Success;
}

bool LightManager::BuildDirectionalCascades(const CameraBuffer* view, DirectionalShadowCascades& outCascades) const
{
	if (!m_DirectionalShadow) return false;
	if (BuildDirectionalShadowCascades(*m_DirectionalShadow, view, outCascades)) return true;
	// 카메라 행렬이 잘못된 뷰는 광원 위치 기준 범위를 사용한다.
	return view && BuildDirectionalShadowCascades(*m_DirectionalShadow, nullptr, outCascades);
}

CameraBuffer LightManager::GetPointShadowCameraBuffer(uint32 faceIndex) const
{
	if (faceIndex < 6)
		return m_PointShadowCameraBuffers[faceIndex];
	return CameraBuffer{};
}

LightShadowData LightManager::GetShadowData(const CameraBuffer& view) const
{
	DirectionalShadowCascades cascades;
	return GetShadowDataFromCascades(BuildDirectionalCascades(&view, cascades) ? &cascades : nullptr);
}

LightShadowData LightManager::GetShadowDataFromCascades(const DirectionalShadowCascades* cascades) const
{
	LightShadowData data{};
	if (cascades && m_DirectionalShadow)
	{
		for (uint32 c = 0; c < MAX_SHADOW_CASCADES; ++c)
			data.LightViewProjMatrices[c] = cascades->Cameras[c].viewProjMatrix;
		data.CascadeSplits = cascades->Splits;
		data.ShadowParams = m_DirectionalShadow->ShadowParams;
	}

	if (m_HasSpotShadow)
	{
		data.SpotViewProjMatrix = m_SpotShadowViewProj;
		data.SpotShadowParams = m_SpotShadowParams;
	}

	if (m_HasPointShadow)
	{
		data.PointShadowParams = m_PointShadowParams;
		data.PointShadowPosRange = m_ShadowLights.PointShadowPosRange;
	}

	return data;
}
#pragma endregion

#pragma region Tiled Lighting
EResult LightManager::EnsureTileBuffers(uint32 width, uint32 height)
{
	if (!m_RHI || width == 0 || height == 0) return EResult::InvalidArgument;

	const uint32 tilesX = (width + 15) / 16;
	const uint32 tilesY = (height + 15) / 16;

	if (m_TileLightGridBuffer && m_TileLightIndexBuffer && m_TileCountX >= tilesX && m_TileCountY >= tilesY)
		return EResult::Success;

	m_TileCountX = tilesX;
	m_TileCountY = tilesY;
	const uint32 totalTiles = tilesX * tilesY;

	Safe_Release(m_TileLightGridBuffer);
	Safe_Release(m_TileLightIndexBuffer);

	// Grid Buffer: 타일당 uint2 (8 bytes)
	const uint32 gridBufferSize = totalTiles * sizeof(uint32) * 2;
	m_TileLightGridBuffer = m_RHI->CreateBuffer(nullptr, gridBufferSize, sizeof(uint32) * 2, ERHIBufferType::Storage);

	// Index List Buffer: 타일당 MAX_LIGHTS_PER_TILE(256) * uint (4 bytes)
	const uint32 indexBufferSize = totalTiles * 256 * sizeof(uint32);
	m_TileLightIndexBuffer = m_RHI->CreateBuffer(nullptr, indexBufferSize, sizeof(uint32), ERHIBufferType::Storage);

	if (!m_TileLightGridBuffer || !m_TileLightIndexBuffer)
	{
		ENGINE_LOG_ERROR("Failed to create tile light buffers.");
		return EResult::Fail;
	}

	return EResult::Success;
}

EResult LightManager::EnsureTiledCullingPipeline()
{
	if (m_TiledCullingPipeline) return EResult::Success;

	auto shaderHandle = ResourceManager::Get().GetResourceHandle<Shader>(L"Resources/Shader/tiledLightCullingCS");
	Shader* csShader = shaderHandle.Get();
	if (!csShader || !csShader->GetRHIShader())
	{
		ENGINE_LOG_ERROR("tiledLightCullingCS shader is not loaded.");
		return EResult::Fail;
	}

	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Compute;
	pipelineDesc.computeShader = csShader->GetRHIShader();

	m_TiledCullingPipeline = m_RHI->CreatePipeline(pipelineDesc);
	if (!m_TiledCullingPipeline)
	{
		ENGINE_LOG_ERROR("Failed to create tiled light culling compute pipeline.");
		return EResult::Fail;
	}

	return EResult::Success;
}

EResult LightManager::DispatchLightCulling(const CameraBuffer& cameraBuffer, RHITexture* positionTexture)
{
	if (!m_RHI || !positionTexture) return EResult::InvalidArgument;

	if (IsFailure(EnsureTiledCullingPipeline()))
		return EResult::Fail;

	const uint32 rtWidth = positionTexture->GetWidth();
	const uint32 rtHeight = positionTexture->GetHeight();
	if (IsFailure(EnsureTileBuffers(rtWidth, rtHeight)))
		return EResult::Fail;

	// 1. Compute 파이프라인 바인딩
	if (IsFailure(m_RHI->BindPipeline(m_TiledCullingPipeline)))
		return EResult::Fail;

	// 2. 카메라 상수 버퍼 바인딩 (b0, space0)
	if (IsFailure(m_RHI->BindConstantBuffer(&cameraBuffer, sizeof(CameraBuffer), 0)))
		return EResult::Fail;

	// 3. 텍스처(gDepth: register(t4, space3)) 및 광원 버퍼 바인딩
	if (IsFailure(m_RHI->BindTexture(positionTexture, MAX_MATERIAL_TEXTURE_SLOTS + 4)))
		return EResult::Fail;

	const uint32 frameIndex = m_RHI->GetFrameResourceIndex();
	if (m_BufferDirty[frameIndex] && IsFailure(UpdateLightBuffer()))
		return EResult::Fail;
	if (IsFailure(m_RHI->BindStorageBuffer(m_LightBuffers[frameIndex], 0)))
		return EResult::Fail;

	// 4. 출력 UAV 버퍼 바인딩 (u0, space3 및 u1, space3)
	if (IsFailure(m_RHI->BindStorageBuffer(nullptr, 1)) || IsFailure(m_RHI->BindStorageBuffer(nullptr, 2)))
		return EResult::Fail;
	// 여러 뷰가 같은 목록을 재사용한다. 이전 뷰의 픽셀 셰이더 읽기가 끝난 뒤에만 덮어쓴다.
	const auto transitionTiles = [&](RHI::ERHIResourceState state)
	{
		const RHI::RHIResourceBarrier barriers[] = {
			{ nullptr, m_TileLightGridBuffer, state },
			{ nullptr, m_TileLightIndexBuffer, state }
		};
		return m_RHI->ResourceBarriers(barriers, 2);
	};
	if (IsFailure(transitionTiles(RHI::ERHIResourceState::UnorderedAccess)))
		return EResult::Fail;
	if (IsFailure(m_RHI->BindComputeStorageBuffer(m_TileLightGridBuffer, 0)))
		return EResult::Fail;
	if (IsFailure(m_RHI->BindComputeStorageBuffer(m_TileLightIndexBuffer, 1)))
		return EResult::Fail;

	// 5. 디스패치 실행 (16x16 픽셀 타일 격자)
	// 셰이더의 16×16 타일 크기와 일치해야 합니다.
	constexpr uint32 tileSize = 16u;
	const uint32 dispatchTilesX = (rtWidth + tileSize - 1u) / tileSize;
	const uint32 dispatchTilesY = (rtHeight + tileSize - 1u) / tileSize;

	if (IsFailure(m_RHI->Dispatch(dispatchTilesX, dispatchTilesY, 1)))
		return EResult::Fail;

	// 6. lightingPS가 t8·t9로 읽는다. UAV 배리어만으로는 DX12의 SRV 상태가 되지 않는다.
	const EResult readResult = transitionTiles(RHI::ERHIResourceState::ShaderResource);

	// 7. 컴퓨트 파이프라인 바인딩 해제 (후속 그래픽스 패스 복원 보장)
	m_RHI->InvalidatePipelineBinding(m_TiledCullingPipeline);

	return readResult;
}
#pragma endregion
