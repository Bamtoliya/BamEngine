#include "TerrainSystem.h"
#include "ComponentEnable.h"
#include "TerrainComponent.h"
#include "WorldComponents.h"
#include "TerrainUtility.h"
#include "TerrainDataFile.h"
#include "ResourceManager.h"
#include "Renderer.h"
#include "RenderPass.h"
#include "PickingManager.h"
#include "Texture.h"
#include "MotionHistory.h"
#include "FrustumCuller.h"
#include "PlatformPath.h"
#include "Functions.h"
#include <chrono>
#include <glm/gtc/color_space.hpp>
#include <glm/gtc/packing.hpp>

namespace
{
	bool TryInferTerrainResolution(std::size_t sampleCount, uint32& resolution)
	{
		const uint64 maxSamples = (std::numeric_limits<uint32>::max)() / sizeof(f32);
		if (sampleCount < 4 || sampleCount > maxSamples)
			return false;

		const uint64 axis = static_cast<uint64>(std::sqrt(static_cast<double>(sampleCount)));
		if (axis * axis != sampleCount)
			return false;

		resolution = static_cast<uint32>(axis - 1);
		return true;
	}

	bool TryResampleTerrainSplatData(const std::vector<uint8>& source, uint32 targetResolution,
		std::size_t targetCount, std::vector<uint8>& result)
	{
		uint32 sourceResolution = 0;
		if (source.size() % 4 != 0 ||
			!TryInferTerrainResolution(source.size() / 4, sourceResolution))
			return false;

		const std::size_t sourceAxis = static_cast<std::size_t>(sourceResolution) + 1;
		const std::size_t targetAxis = static_cast<std::size_t>(targetResolution) + 1;
		std::vector<uint8> candidate(targetCount * 4);

		for (std::size_t z = 0; z < targetAxis; ++z)
		{
			const uint64 sourceZ = (static_cast<uint64>(z) * sourceResolution +
				targetResolution / 2) / targetResolution;

			for (std::size_t x = 0; x < targetAxis; ++x)
			{
				const uint64 sourceX = (static_cast<uint64>(x) * sourceResolution +
					targetResolution / 2) / targetResolution;
				const std::size_t sourceIndex = (sourceZ * sourceAxis + sourceX) * 4;
				const std::size_t targetIndex = (z * targetAxis + x) * 4;
				std::copy_n(source.data() + sourceIndex, 4, candidate.data() + targetIndex);
			}
		}

		result.swap(candidate);
		return true;
	}
}

namespace
{
	// 레이어 에셋이 없거나 알베도가 없을 때의 색과 반복 길이. 0~2는 이전 고정 셰이더의 잔디·암석·흙 색, 반복 5m(이전 0.2배율)와 같다.
	constexpr vec4 DefaultLayerTints[HeightfieldDrawData::MaxLayers] = {
		{ 0.35f, 0.65f, 0.25f, 1.0f }, { 0.48f, 0.45f, 0.42f, 1.0f }, { 0.55f, 0.42f, 0.28f, 1.0f }, { 0.70f, 0.68f, 0.60f, 1.0f },
		{ 0.30f, 0.45f, 0.70f, 1.0f }, { 0.80f, 0.75f, 0.45f, 1.0f }, { 0.60f, 0.35f, 0.55f, 1.0f }, { 0.85f, 0.85f, 0.90f, 1.0f } };
	constexpr f32 DefaultLayerTiling = 5.0f;
	constexpr f32 DefaultLayerRoughness = 0.85f;
	constexpr f32 DefaultLayerMetallic = 0.0f;

	void BuildHoleMaskBytes(const std::vector<uint8>& attributes, std::size_t sampleCount, std::vector<uint8>& outMask)
	{
		outMask.resize(sampleCount);
		const uint8 holeAttr = static_cast<uint8>(ETerrainAttribute::Hole);
		for (std::size_t i = 0; i < sampleCount; ++i)
			outMask[i] = (i < attributes.size() && attributes[i] == holeAttr) ? 255u : 0u;
	}

	RHITexture* GetFallbackLayerTexture()
	{
		static ResourceHandle<Texture> white;
		static bool requested = false;
		if (!requested)
		{
			requested = true;
			white = ResourceManager::Get().GetResourceHandle<Texture>(L"Engine://Texture/white1x1.png");
			if (!white.Get()) white = ResourceHandle<Texture>(ResourceManager::Get().LoadFile(L"Engine://Texture/white1x1.png"));
		}
		return white.Get() ? white->GetRHITexture() : nullptr;
	}

	void FillTerrainLayerDrawData(const TerrainComponent& terrain, HeightfieldDrawData& draw)
	{
		// 흰 텍스처가 없으면 스플랫 텍스처라도 묶어 이전 드로우의 슬롯을 읽지 않게 한다.
		RHITexture* fallback = GetFallbackLayerTexture();
		if (!fallback) fallback = terrain.SplatmapTexture.get();
		for (uint32 layer = 0; layer < HeightfieldDrawData::MaxLayers; ++layer)
		{
			const auto* asset = layer < terrain.Layers.size() ? terrain.Layers[layer].Layer.Get() : nullptr;
			const Texture* albedo = asset ? asset->GetSettings().Albedo.Get() : nullptr;
			RHITexture* texture = albedo ? albedo->GetRHITexture() : nullptr;
			draw.layerTextures[layer] = texture ? texture : fallback;
			draw.layerTints[layer] = texture ? vec4(1.0f) : DefaultLayerTints[layer];
			const f32 tiling = asset ? asset->GetSettings().Tiling : DefaultLayerTiling;
			draw.layerTiling[layer] = std::isfinite(tiling) && tiling > 0.01f ? tiling : DefaultLayerTiling;

			const Texture* normalMap = asset ? asset->GetSettings().NormalTexture.Get() : nullptr;
			RHITexture* normalTexture = normalMap ? normalMap->GetRHITexture() : nullptr;
			draw.layerNormalTextures[layer] = normalTexture ? normalTexture : fallback;

			const Texture* ormhMap = asset ? asset->GetSettings().ORMHTexture.Get() : nullptr;
			RHITexture* ormhTexture = ormhMap ? ormhMap->GetRHITexture() : nullptr;
			draw.layerOrmhTextures[layer] = ormhTexture ? ormhTexture : fallback;

			const f32 rawRoughness = asset ? asset->GetSettings().Roughness : DefaultLayerRoughness;
			const f32 rawMetallic = asset ? asset->GetSettings().Metallic : DefaultLayerMetallic;
			const f32 roughness = std::isfinite(rawRoughness) ? std::clamp(rawRoughness, 0.04f, 1.0f) : DefaultLayerRoughness;
			const f32 metallic = std::isfinite(rawMetallic) ? std::clamp(rawMetallic, 0.0f, 1.0f) : DefaultLayerMetallic;
			const uint32 flags = (ormhTexture ? 1u : 0u) | ((asset && asset->GetSettings().UseTriplanar) ? 2u : 0u);
			draw.layerPbrParams[layer] = vec4(roughness, metallic, normalTexture ? 1.0f : 0.0f, static_cast<f32>(flags));
		}

		const f32 contrast = std::isfinite(terrain.HeightBlendContrast) ? std::clamp(terrain.HeightBlendContrast, 0.0f, 1.0f) : 0.25f;
		const f32 macroScale = std::isfinite(terrain.MacroTilingScale) ? std::clamp(terrain.MacroTilingScale, 0.05f, 1.0f) : 0.2f;
		const f32 macroStart = std::isfinite(terrain.MacroBlendStartDistance) ? (std::max)(0.0f, terrain.MacroBlendStartDistance) : 40.0f;
		const f32 macroEnd = std::isfinite(terrain.MacroBlendEndDistance) ? (std::max)(0.0f, terrain.MacroBlendEndDistance) : 140.0f;
		const f32 macroStrength = std::isfinite(terrain.MacroBlendStrength) ? std::clamp(terrain.MacroBlendStrength, 0.0f, 1.0f) : 0.5f;
		draw.shadingParams = vec4(contrast, macroScale, macroStart, macroEnd);
		draw.shadingExtra = vec4(macroStrength, 0.0f, 0.0f, 0.0f);
	}
	vec3 GetFoliageTerrainLayerColor(const TerrainComponent& terrain, uint32 layer)
	{
		const vec3 fallback(DefaultLayerTints[layer]);
		const auto* asset = layer < terrain.Layers.size() ? terrain.Layers[layer].Layer.Get() : nullptr;
		const auto* albedo = asset ? asset->GetSettings().Albedo.Get() : nullptr;
		if (!albedo) return fallback;

		const auto& header = albedo->GetCachedHeader();
		const bool bgra = header.format == ETextureFormat::B8G8R8A8_UNORM || header.format == ETextureFormat::B8G8R8A8_UNORM_SRGB;
		const bool srgb = header.format == ETextureFormat::R8G8B8A8_UNORM_SRGB || header.format == ETextureFormat::B8G8R8A8_UNORM_SRGB;
		// shortcut: CPU RGBA8/BGRA8만 읽는다. 압축 알베도 색이 필요하면 텍스처 임포트에서 대표색을 보관한다.
		if ((!bgra && !srgb && header.format != ETextureFormat::R8G8B8A8_UNORM) ||
			header.dimension != ETextureDimension::Texture2D || header.arraySize != 1u ||
			header.width == 0 || header.height == 0)
			return fallback;

		const auto& bytes = albedo->GetTempData();
		if (header.width > bytes.size() / 4u / header.height) return fallback;

		// 레이어 기본 밉의 4×4 영역 중심을 읽어 지면 색의 저주파 성분을 얻는다.
		vec3 total(0.0f);
		for (uint32 y = 0; y < 4u; ++y)
		{
			const size_t row = (static_cast<size_t>(header.height) * (2u * y + 1u)) / 8u;
			for (uint32 x = 0; x < 4u; ++x)
			{
				const size_t column = (static_cast<size_t>(header.width) * (2u * x + 1u)) / 8u;
				const size_t offset = (row * header.width + column) * 4u;
				const vec3 rgb = vec3(bytes[offset + (bgra ? 2u : 0u)], bytes[offset + 1u], bytes[offset + (bgra ? 0u : 2u)]) / 255.0f;
				total += srgb ? glm::convertSRGBToLinear(rgb) : rgb;
			}
		}
		return total / 16.0f;
	}

	mat4 BuildFoliageLocalMatrix(const TerrainFoliageInstance& inst)
	{
		vec3 up = inst.LocalNormal;
		const f32 upLenSq = glm::dot(up, up);
		up = upLenSq > 1e-6f ? (up * glm::inversesqrt(upLenSq)) : vec3(0.0f, 1.0f, 0.0f);

		const vec3 refForward(std::sin(inst.Yaw), 0.0f, std::cos(inst.Yaw));
		vec3 right = glm::cross(up, refForward);
		const f32 rightLenSq = glm::dot(right, right);
		if (rightLenSq < 1e-6f) right = vec3(1.0f, 0.0f, 0.0f);
		else right *= glm::inversesqrt(rightLenSq);
		const vec3 forward = glm::normalize(glm::cross(right, up));

		mat4 m(1.0f);
		m[0] = vec4(right * inst.Scale, 0.0f);
		m[1] = vec4(up * inst.Scale, 0.0f);
		m[2] = vec4(forward * inst.Scale, 0.0f);
		m[3] = vec4(inst.LocalPosition, 1.0f);
		return m;
	}
}

EResult TerrainSystem::Initialize(void* arg)
{
	(void)arg;
	return EResult::Success;
}

void TerrainSystem::Free()
{
	m_PendingTileLoads.clear();
	m_FoliageCardMeshes = {};
}

TerrainSystem* TerrainSystem::Create(void* arg)
{
	auto* instance = new TerrainSystem();
	if (IsFailure(instance->Initialize(arg)))
	{
		instance->Free();
		delete instance;
		return nullptr;
	}
	return instance;
}

bool TerrainSystem::EnsureTerrainResources(TerrainComponent& terrain)
{
	// 편집 모드에서는 OnUpdate(Gameplay 단계)가 돌지 않고 OnSubmit만 이 함수를 부르므로 데이터 동기화도 여기서 한다.
	TerrainDataFile::LoadIfChanged(terrain);
	TerrainUtility::EnsureLayerData(terrain);

	uint32 axisCount = 0;
	std::size_t sampleCount = 0;

	if (!std::isfinite(terrain.Width) || terrain.Width <= 0.f ||
		!std::isfinite(terrain.Length) || terrain.Length <= 0.f ||
		!std::isfinite(terrain.MaxHeight) || terrain.MaxHeight < 0.f ||
		!TerrainUtility::TryGetGridLayout(terrain.Resolution, axisCount, sampleCount))
		return false;

	const f32 stepX = terrain.Width / static_cast<f32>(terrain.Resolution);
	const f32 stepZ = terrain.Length / static_cast<f32>(terrain.Resolution);
	if (!std::isfinite(stepX) || stepX <= 0.f || !std::isfinite(stepZ) || stepZ <= 0.f)
		return false;

	const bool useChunks = terrain.EnableChunkLOD && terrain.ChunkCountPerAxis > 1 && terrain.Resolution > 1;
	const bool heightLayoutMatches = terrain.HeightData.size() == sampleCount;
	const bool splatLayoutMatches = terrain.SplatData.size() == sampleCount * 4;

	const bool meshMatches = useChunks || (terrain.GridMesh &&
		terrain.GridMesh->GetVertexCount() == sampleCount &&
		terrain.GridMesh->GetMin().x == -terrain.Width * 0.5f &&
		terrain.GridMesh->GetMax().x == terrain.Width * 0.5f &&
		terrain.GridMesh->GetMin().z == -terrain.Length * 0.5f &&
		terrain.GridMesh->GetMax().z == terrain.Length * 0.5f);

	const auto textureMatches = [&](const std::shared_ptr<RHITexture>& texture, ETextureFormat format)
		{
			return texture && texture->GetWidth() == axisCount &&
				texture->GetHeight() == axisCount && texture->GetFormat() == format;
		};

	const bool heightTextureMatches = textureMatches(terrain.HeightmapTexture, ETextureFormat::R32_FLOAT);
	const bool splatTextureMatches = textureMatches(terrain.SplatmapTexture, ETextureFormat::R8G8B8A8_UNORM);
	// 레이어 4~7 평면과 속성 맵은 EnsureLayerData가 크기를 맞춘다. 크기가 맞을 때만 텍스처를 만든다.
	const bool extraLayoutMatches = terrain.SplatDataExtra.size() == sampleCount * 4;
	const bool extraTextureMatches = textureMatches(terrain.SplatmapExtraTexture, ETextureFormat::R8G8B8A8_UNORM);
	const bool holeMaskLayoutMatches = terrain.AttributeData.size() == sampleCount;
	const bool holeMaskTextureMatches = textureMatches(terrain.HoleMaskTexture, ETextureFormat::R8_UNORM);

	if (heightLayoutMatches && splatLayoutMatches && meshMatches &&
		heightTextureMatches && splatTextureMatches && (!extraLayoutMatches || extraTextureMatches) &&
		(!holeMaskLayoutMatches || holeMaskTextureMatches))
	{
		if (useChunks) EnsureTerrainChunks(terrain);
		return true;
	}

	RHI* rhi = Renderer::Get().GetRHI();
	if (!rhi)
		return false;

	TerrainComponent candidate = terrain;

	for (const f32 height : candidate.HeightData)
	{
		if (!std::isfinite(height) || height < 0.f || height > 1.f)
			return false;
	}

	if (!heightLayoutMatches)
	{
		candidate.ChunkBoundsDirty = true;
		if (candidate.HeightData.empty())
		{
			candidate.HeightData.resize(sampleCount);
			const f32 center = static_cast<f32>(terrain.Resolution) * 0.5f;

			for (uint32 z = 0; z < axisCount; ++z)
			{
				for (uint32 x = 0; x < axisCount; ++x)
				{
					const f32 dx = (static_cast<f32>(x) - center) / center;
					const f32 dz = (static_cast<f32>(z) - center) / center;
					candidate.HeightData[static_cast<std::size_t>(z) * axisCount + x] =
						std::max(0.f, 1.f - dx * dx - dz * dz);
				}
			}
		}
		else
		{
			uint32 sourceResolution = 0;
			if (!TryInferTerrainResolution(candidate.HeightData.size(), sourceResolution) ||
				!TerrainUtility::ResampleHeightData(
					candidate.HeightData, sourceResolution, terrain.Resolution, candidate.HeightData))
				return false;
		}
	}

	if (!splatLayoutMatches)
	{
		if (candidate.SplatData.empty())
		{
			candidate.SplatData.assign(sampleCount * 4, 0);
			for (std::size_t index = 0; index < sampleCount; ++index)
				candidate.SplatData[index * 4] = 255;
		}
		else if (!TryResampleTerrainSplatData(
			candidate.SplatData, terrain.Resolution, sampleCount, candidate.SplatData))
		{
			return false;
		}
	}

	if (!meshMatches)
	{
		Mesh* mesh = TerrainUtility::CreateGridMesh(terrain.Width, terrain.Length, terrain.Resolution);
		if (!mesh)
			return false;

		candidate.GridMesh = std::shared_ptr<Mesh>(mesh, [](Mesh* value)
			{
				value->Free();
				delete value;
			});
	}

	const auto createTexture = [&](ETextureFormat format, void* data, uint32 dataSize)
		{
			RHITextureDesc desc{};
			desc.width = axisCount;
			desc.height = axisCount;
			desc.format = format;
			desc.dimension = ETextureDimension::Texture2D;
			desc.usage = ETextureUsage::Sampler;
			desc.data = data;
			desc.dataSize = dataSize;

			return std::shared_ptr<RHITexture>(rhi->CreateTexture(desc),
				[](RHITexture* value) { Safe_Release(value); });
		};

	if (!heightLayoutMatches || !heightTextureMatches)
	{
		candidate.HeightmapTexture = createTexture(ETextureFormat::R32_FLOAT,
			candidate.HeightData.data(), static_cast<uint32>(sampleCount * sizeof(f32)));

		if (!candidate.HeightmapTexture)
			return false;

		candidate.IsDirty = false;
		candidate.HeightDirtyRegion.reset();
	}

	if (!splatLayoutMatches || !splatTextureMatches)
	{
		candidate.SplatmapTexture = createTexture(ETextureFormat::R8G8B8A8_UNORM,
			candidate.SplatData.data(), static_cast<uint32>(sampleCount * 4));

		if (!candidate.SplatmapTexture)
			return false;

		candidate.IsSplatDirty = false;
		candidate.SplatDirtyRegion.reset();
	}

	if (extraLayoutMatches && !extraTextureMatches)
	{
		candidate.SplatmapExtraTexture = createTexture(ETextureFormat::R8G8B8A8_UNORM,
			candidate.SplatDataExtra.data(), static_cast<uint32>(sampleCount * 4));
		if (!candidate.SplatmapExtraTexture)
			return false;
	}

	if (holeMaskLayoutMatches && !holeMaskTextureMatches)
	{
		std::vector<uint8> holeMask;
		BuildHoleMaskBytes(candidate.AttributeData, sampleCount, holeMask);
		candidate.HoleMaskTexture = createTexture(ETextureFormat::R8_UNORM,
			holeMask.data(), static_cast<uint32>(holeMask.size()));
		if (!candidate.HoleMaskTexture)
			return false;
		candidate.IsAttributeDirty = false;
		candidate.AttributeDirtyRegion.reset();
	}

	terrain = std::move(candidate);
	if (useChunks) EnsureTerrainChunks(terrain);
	return true;
}

void TerrainSystem::EnsureTerrainChunks(TerrainComponent& terrain)
{
	const uint32 effectiveChunks = std::clamp(terrain.ChunkCountPerAxis, 1u,
		(std::min)(terrain.Resolution, TerrainComponent::MaxChunkCountPerAxis));
	const std::size_t expectedCount = static_cast<std::size_t>(effectiveChunks) * effectiveChunks;

	const bool layoutChanged = terrain.BuiltChunkCountPerAxis != effectiveChunks ||
		terrain.BuiltChunkResolution != terrain.Resolution ||
		terrain.BuiltChunkWidth != terrain.Width ||
		terrain.BuiltChunkLength != terrain.Length ||
		terrain.Chunks.size() != expectedCount;

	if (layoutChanged)
	{
		terrain.Chunks.clear();
		terrain.Chunks.reserve(expectedCount);
		for (uint32 cz = 0; cz < effectiveChunks; ++cz)
		{
			for (uint32 cx = 0; cx < effectiveChunks; ++cx)
			{
				TerrainChunkRuntime chunk{};
				chunk.ChunkX = cx;
				chunk.ChunkZ = cz;
				chunk.CurrentLOD = TerrainComponent::MaxLODLevels;
				if (!TerrainUtility::ComputeChunkRange(terrain.Resolution, effectiveChunks, cx, cz,
					chunk.MinVertexX, chunk.MaxVertexX, chunk.MinVertexZ, chunk.MaxVertexZ,
					chunk.UVOffset, chunk.UVScale))
					continue;
				terrain.Chunks.push_back(std::move(chunk));
			}
		}

		terrain.BuiltChunkCountPerAxis = effectiveChunks;
		terrain.BuiltChunkResolution = terrain.Resolution;
		terrain.BuiltChunkWidth = terrain.Width;
		terrain.BuiltChunkLength = terrain.Length;
		terrain.ChunkBoundsDirty = true;
	}

	if (terrain.BuiltChunkMaxHeight != terrain.MaxHeight)
		terrain.ChunkBoundsDirty = true;

	if (terrain.ChunkBoundsDirty)
		UpdateTerrainChunkBounds(terrain);
}

void TerrainSystem::UpdateTerrainChunkBounds(TerrainComponent& terrain)
{
	for (auto& chunk : terrain.Chunks)
	{
		TerrainUtility::ComputeChunkLocalBounds(terrain,
			chunk.MinVertexX, chunk.MaxVertexX, chunk.MinVertexZ, chunk.MaxVertexZ, chunk.LocalBounds);
	}
	terrain.BuiltChunkMaxHeight = terrain.MaxHeight;
	terrain.ChunkBoundsDirty = false;
}

std::shared_ptr<Mesh> TerrainSystem::EnsureChunkLodMesh(const TerrainComponent& terrain, TerrainChunkRuntime& chunk, uint32 lodLevel)
{
	const uint32 lod = (std::min)(lodLevel, TerrainComponent::MaxLODLevels - 1u);
	if (chunk.LodMeshes[lod]) return chunk.LodMeshes[lod];

	const uint32 lodStep = 1u << lod;
	// 인접 LOD 청크 간 경계 크랙(T-junction)을 막기 위한 경계 스커트 깊이(로컬 Y 오프셋).
	const f32 cellSize = (std::max)(terrain.Width, terrain.Length) / static_cast<f32>((std::max)(terrain.Resolution, 1u));
	const f32 skirtDepth = std::clamp((std::max)(terrain.MaxHeight * 0.05f, cellSize * static_cast<f32>(lodStep) * 1.5f), 0.25f, 8.0f);
	Mesh* mesh = TerrainUtility::CreateChunkGridMesh(terrain.Width, terrain.Length, terrain.Resolution,
		chunk.MinVertexX, chunk.MaxVertexX, chunk.MinVertexZ, chunk.MaxVertexZ, lodStep, skirtDepth);
	if (!mesh) return nullptr;

	chunk.LodMeshes[lod] = std::shared_ptr<Mesh>(mesh, [](Mesh* value)
		{
			value->Free();
			delete value;
		});
	return chunk.LodMeshes[lod];
}

std::shared_ptr<Mesh> TerrainSystem::EnsureProxyMesh(TerrainComponent& terrain)
{
	if (terrain.ProxyMesh &&
		terrain.ProxyMesh->GetMin().x == -terrain.Width * 0.5f &&
		terrain.ProxyMesh->GetMax().x == terrain.Width * 0.5f &&
		terrain.ProxyMesh->GetMin().z == -terrain.Length * 0.5f &&
		terrain.ProxyMesh->GetMax().z == terrain.Length * 0.5f)
		return terrain.ProxyMesh;

	const f32 skirtDepth = std::clamp(terrain.MaxHeight * 0.08f, 0.5f, 8.0f);
	Mesh* mesh = TerrainUtility::CreateProxyGridMesh(terrain.Width, terrain.Length, terrain.Resolution, skirtDepth);
	if (!mesh) return nullptr;
	terrain.ProxyMesh = std::shared_ptr<Mesh>(mesh, [](Mesh* value)
		{
			value->Free();
			delete value;
		});
	return terrain.ProxyMesh;
}

void TerrainSystem::StartAsyncTileLoad(uint64 tileKey, TerrainComponent& terrain)
{
	if (m_PendingTileLoads.find(tileKey) != m_PendingTileLoads.end())
	{
		terrain.TileStreamState = ETerrainTileStreamState::LoadingAsync;
		return;
	}
	if (terrain.DataPath.empty())
	{
		terrain.TileStreamState = ETerrainTileStreamState::Loaded;
		return;
	}

	const std::filesystem::path resolved = PlatformPath::ResolveUri(terrain.DataPath);
	AsyncTileLoadJob job{};
	job.DataPath = terrain.DataPath;
	job.Future = std::async(std::launch::async, [resolved]() -> std::optional<TerrainDataContent>
		{
			TerrainDataContent content;
			if (!TerrainDataFile::Read(resolved, content))
				return std::nullopt;
			return content;
		});
	m_PendingTileLoads.emplace(tileKey, std::move(job));
	terrain.TileStreamState = ETerrainTileStreamState::LoadingAsync;
}

Mesh* TerrainSystem::EnsureFoliageCardMesh(ETerrainFoliageCardPreset preset)
{
	const auto value = static_cast<uint32>(preset);
	if (value == 0u || value > m_FoliageCardMeshes.size()) return nullptr;
	auto& cached = m_FoliageCardMeshes[value - 1u];
	if (!cached)
	{
		if (Mesh* mesh = TerrainUtility::CreateFoliageCardMesh(preset))
			cached.reset(mesh, [](Mesh* resource) { resource->Free(); delete resource; });
	}
	return cached.get();
}

void TerrainSystem::PollAsyncTileLoad(uint64 tileKey, TerrainComponent& terrain)
{
	auto it = m_PendingTileLoads.find(tileKey);
	if (it == m_PendingTileLoads.end())
	{
		if (terrain.TileStreamState == ETerrainTileStreamState::LoadingAsync)
			terrain.TileStreamState = ETerrainTileStreamState::Unloaded;
		return;
	}

	if (it->second.Future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		return;

	std::optional<TerrainDataContent> result = it->second.Future.get();
	const std::string loadedPath = it->second.DataPath;
	m_PendingTileLoads.erase(it);

	if (result.has_value())
	{
		terrain.HeightData = std::move(result->Heights);
		terrain.SplatData = std::move(result->Splat);
		terrain.SplatDataExtra = std::move(result->SplatExtra);
		terrain.AttributeData = std::move(result->Attributes);
		terrain.LoadedDataPath = loadedPath;
		terrain.IsDataDirty = false;
		terrain.MarkHeightDirty();
		terrain.MarkSplatDirty();
		terrain.MarkAttributeDirty();
	}
	terrain.TileStreamState = ETerrainTileStreamState::Loaded;
}

void TerrainSystem::UpdateTerrainHeightmap(TerrainComponent& terrain)
{
	if (!terrain.IsDirty || !terrain.HeightmapTexture) return;

	RHI* rhi = Renderer::Get().GetRHI();
	if (!rhi) return;

	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TerrainUtility::TryGetGridLayout(terrain.Resolution, axisCount, sampleCount) ||
		terrain.HeightData.size() != sampleCount)
		return;

	const PixelRect fullRegion{ 0, 0, axisCount, axisCount };
	PixelRect region = terrain.HeightDirtyRegion.value_or(fullRegion);

	// 이전 해상도의 영역 등이 남아 있다면 전체 갱신으로 처리합니다.
	if (region.IsEmpty() || region.maxX > axisCount || region.maxY > axisCount)
		region = fullRegion;

	RHITextureDesc desc{};
	desc.width = region.Width();
	desc.height = region.Height();
	desc.format = ETextureFormat::R32_FLOAT;
	desc.dimension = ETextureDimension::Texture2D;
	desc.usage = ETextureUsage::Sampler;
	desc.dataSize = static_cast<uint32>(static_cast<uint64>(desc.width) * desc.height * sizeof(f32));

	std::vector<f32> uploadData;
	const bool isFullUpload = region.minX == 0 && region.minY == 0 &&
		region.maxX == axisCount && region.maxY == axisCount;

	if (isFullUpload)
	{
		desc.data = terrain.HeightData.data();
	}
	else
	{
		uploadData.resize(static_cast<std::size_t>(desc.width) * desc.height);

		for (uint32 row = 0; row < desc.height; ++row)
		{
			const std::size_t sourceIndex = static_cast<std::size_t>(region.minY + row) * axisCount + region.minX;
			const std::size_t targetIndex = static_cast<std::size_t>(row) * desc.width;
			std::copy_n(terrain.HeightData.data() + sourceIndex, desc.width, uploadData.data() + targetIndex);
		}

		desc.data = uploadData.data();
	}

	if (IsSuccess(rhi->UploadTextureData(terrain.HeightmapTexture.get(), desc, region.minX, region.minY)))
	{
		terrain.IsDirty = false;
		terrain.HeightDirtyRegion.reset();
	}
}

void TerrainSystem::OnUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	(void)registry;
	(void)dt;

	for (Scene* scene : activeScenes)
	{
		if (!scene) continue;
		auto view = scene->GetRegistry().view<TerrainComponent>();
		for (auto [entity, terrain] : view.each())
		{
			if (!IsComponentEnabled<TerrainComponent>(scene->GetRegistry(), entity)) continue;
			if (terrain.TileStreamState != ETerrainTileStreamState::Loaded || terrain.IsTileManuallyUnloaded) continue;
			EnsureTerrainResources(terrain);
		}
	}
}

void TerrainSystem::OnSubmit(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	(void)registry;
	(void)dt;

	m_LastFrameStats = {};

	auto& renderer = Renderer::Get();
	struct TargetPassEntry
	{
		RenderPass* pass = nullptr;
		CameraBuffer camera{};
		bool hasCamera = false;
		CameraBuffer lodCamera{};
		bool hasLODCamera = false;
		bool isShadow = false;
	};
	vector<TargetPassEntry> targetPasses;

	for (const auto& viewport : renderer.GetActiveViewportCameras())
	{
		RenderPass* pass = viewport.renderPass;
		if (!pass) continue;

		const ERenderPassType passType = pass->GetPassType();
		const bool isShadowPass = passType == ERenderPassType::Shadow;
		if (!isShadowPass && !viewport.hasCamera) continue;

		if (passType != ERenderPassType::Geometry && passType != ERenderPassType::Forward && !isShadowPass)
			continue;

		const auto exists = std::find_if(targetPasses.begin(), targetPasses.end(),
			[pass](const TargetPassEntry& entry) { return entry.pass == pass; });
		if (exists == targetPasses.end())
		{
			targetPasses.push_back({ pass, viewport.cameraBuffer, viewport.hasCamera,
				viewport.lodCamera, viewport.hasLODCamera, isShadowPass });
		}
	}

	if (targetPasses.empty()) return;

	for (Scene* scene : activeScenes)
	{
		if (!scene) continue;

		auto view = scene->GetRegistry().view<TerrainComponent, WorldTransformComponent, FlagComponent>();
		for (auto [entity, terrain, worldTransform, flag] : view.each())
		{
			if (!IsComponentEnabled<TerrainComponent>(scene->GetRegistry(), entity)) continue;
			if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;

			const uint32 sceneHash = static_cast<uint32>(std::hash<const Scene*>{}(scene)) | 1u;
			const uint32 entityId = static_cast<uint32>(entt::to_integral(entity));
			const uint64 tileKey = (static_cast<uint64>(sceneHash) << 32u) | static_cast<uint64>(entityId);

			// L4-2: 타일 단위 비동기 디스크 스트리밍 & 수동 언로드/핀 고정 평가.
			BoundingBox tileLocalBounds(vec3(-terrain.Width * 0.5f, 0.0f, -terrain.Length * 0.5f),
				vec3(terrain.Width * 0.5f, (std::max)(terrain.MaxHeight, 0.0f), terrain.Length * 0.5f));
			BoundingBox tileWorldBounds{};
			const bool hasTileBounds = TerrainUtility::ComputeChunkWorldBounds(tileLocalBounds, worldTransform.worldMatrix, tileWorldBounds);
			f32 minTileDistance = 0.0f;
			bool anyTileRefCamera = false;
			if (hasTileBounds)
			{
				minTileDistance = (std::numeric_limits<f32>::max)();
				for (const TargetPassEntry& target : targetPasses)
				{
					if (!target.hasLODCamera && !target.hasCamera) continue;
					const vec3 refPos = target.hasLODCamera ? target.lodCamera.cameraPosition : target.camera.cameraPosition;
					minTileDistance = (std::min)(minTileDistance, TerrainUtility::ComputeDistanceToBoundingBox(refPos, tileWorldBounds));
					anyTileRefCamera = true;
				}
				if (!anyTileRefCamera) minTileDistance = 0.0f;
			}

			if (terrain.TileStreamState == ETerrainTileStreamState::LoadingAsync)
				PollAsyncTileLoad(tileKey, terrain);

			const bool canDiskUnload = !terrain.IsTilePinned && !terrain.DataPath.empty() && !terrain.IsDataDirty;
			const bool distanceUnloaded = canDiskUnload && anyTileRefCamera && terrain.TileStreamingDistance > 0.0f &&
				!TerrainUtility::ShouldChunkBeLoaded(minTileDistance, terrain.TileStreamState == ETerrainTileStreamState::Loaded,
					terrain.TileStreamingDistance, terrain.LODHysteresis);

			if (terrain.IsTileManuallyUnloaded || distanceUnloaded)
			{
				if (terrain.TileStreamState != ETerrainTileStreamState::Unloaded)
				{
					terrain.TileStreamState = ETerrainTileStreamState::Unloaded;
					terrain.IsUsingProxyLod = false;
					terrain.ProxyMesh.reset();
					for (auto& chunk : terrain.Chunks)
					{
						chunk.IsLoaded = false;
						chunk.LodMeshes = {};
						chunk.PassLODs.clear();
					}
					if (canDiskUnload)
					{
						terrain.HeightData.clear();
						terrain.SplatData.clear();
						terrain.SplatDataExtra.clear();
						terrain.AttributeData.clear();
					}
				}
				terrain.ChunkStats = {};
				terrain.ChunkStats.TotalChunks = static_cast<uint32>(terrain.Chunks.size());
				terrain.ChunkStats.UnloadedChunks = terrain.ChunkStats.TotalChunks;
				continue;
			}

			if (terrain.TileStreamState == ETerrainTileStreamState::Unloaded)
			{
				StartAsyncTileLoad(tileKey, terrain);
				if (terrain.TileStreamState == ETerrainTileStreamState::LoadingAsync)
					continue;
			}
			else if (terrain.TileStreamState == ETerrainTileStreamState::LoadingAsync)
			{
				continue;
			}

			if (!EnsureTerrainResources(terrain))
				continue;

			UpdateTerrainHeightmap(terrain);
			UpdateTerrainSplatmap(terrain);
			UpdateTerrainHoleMask(terrain);

			// 이전 씬의 구형 키(Resources/Material/TerrainMaterial)나 빈 핸들은 찾지 못하므로 엔진 기본 머티리얼로 그린다(컴포넌트 값은 바꾸지 않는다).
			MaterialInterface* material = terrain.TerrainMaterial.Get();
			if (!material)
			{
				static ResourceHandle<Material> defaultMaterial;
				static bool defaultMaterialRequested = false; // 실패해도 매 프레임 다시 읽고 로그를 남기지 않게 한 번만 시도한다
				if (!defaultMaterialRequested)
				{
					defaultMaterialRequested = true;
					defaultMaterial = ResourceHandle<Material>(ResourceManager::Get().LoadFile(TerrainComponent::DefaultMaterialUri));
				}
				material = defaultMaterial.Get();
			}

			// 레이어 4~7·구멍 마스크 텍스처가 없으면 셰이더가 다른 드로우의 슬롯을 읽으므로 그리지 않는다(EnsureLayerData 후 바로 만들어진다).
			if (!material || !terrain.HeightmapTexture || !terrain.SplatmapTexture || !terrain.SplatmapExtraTexture ||
				!terrain.HoleMaskTexture || terrain.IsDirty || terrain.IsSplatDirty || terrain.IsAttributeDirty)
				continue;

			if (terrain.Resolution == 0 ||
				!std::isfinite(terrain.Width) || terrain.Width <= 0.f ||
				!std::isfinite(terrain.Length) || terrain.Length <= 0.f ||
				!std::isfinite(terrain.MaxHeight) || terrain.MaxHeight < 0.f)
				continue;

			const uint64 axisCount = static_cast<uint64>(terrain.Resolution) + 1;
			if (terrain.HeightmapTexture->GetWidth() != axisCount ||
				terrain.HeightmapTexture->GetHeight() != axisCount)
				continue;

			const vec2 cellSpacing(terrain.Width / static_cast<f32>(terrain.Resolution),
				terrain.Length / static_cast<f32>(terrain.Resolution));

			if (!std::isfinite(cellSpacing.x) || !std::isfinite(cellSpacing.y) ||
				cellSpacing.x <= 0.f || cellSpacing.y <= 0.f)
				continue;

			const uint64 baseMotionStamp = MakeHeightfieldMotionStamp(terrain.HeightmapTexture.get(), terrain.MaxHeight, cellSpacing.x, cellSpacing.y);
			const uint32 pickingId = PickingManager::Get().RegisterPickingEntity<TerrainComponent>(scene, entity);

			HeightfieldDrawData baseHeightfield{};
			baseHeightfield.heightmap = terrain.HeightmapTexture;
			baseHeightfield.splatmap = terrain.SplatmapTexture;
			baseHeightfield.splatmapExtra = terrain.SplatmapExtraTexture;
			baseHeightfield.holeMask = terrain.HoleMaskTexture;
			FillTerrainLayerDrawData(terrain, baseHeightfield);
			baseHeightfield.maxHeight = terrain.MaxHeight;
			baseHeightfield.cellSpacing = cellSpacing;

			// L4-2: 초원거리 타일은 청크 분할 대신 단일 저해상도 프록시 메시 1개로 대체 제출한다.
			const bool useProxyLod = anyTileRefCamera && terrain.ProxyLodDistance > 0.0f && minTileDistance > terrain.ProxyLodDistance;
			terrain.IsUsingProxyLod = useProxyLod;
			if (useProxyLod)
			{
				if (const std::shared_ptr<Mesh> proxyMesh = EnsureProxyMesh(terrain))
				{
					StaticDrawCommand command;
					command.mesh = proxyMesh.get();
					command.material = material;
					command.worldMatrix = worldTransform.worldMatrix;
					command.objectId = { sceneHash, entityId, 0xFFFFu };
					command.motionStamp = CombineMotionStamp(baseMotionStamp, TerrainComponent::MaxLODLevels);
					command.pickingId = pickingId;
					if (hasTileBounds) command.worldBounds = tileWorldBounds;
					command.heightfield = baseHeightfield;
					command.heightfield->gridMesh = proxyMesh;

					terrain.ChunkStats = { 1u, 1u, 1u, 0u, 0u, { 0u, 0u, 0u, 1u } };
					m_LastFrameStats.TotalChunks += 1u;
					m_LastFrameStats.LoadedChunks += 1u;
					m_LastFrameStats.VisibleChunks += 1u;
					m_LastFrameStats.LodChunkCounts[3] += 1u;

					for (const TargetPassEntry& target : targetPasses)
					{
						if (!target.pass->IsAcceptsBlendMode(material->GetBlendMode())) continue;
						renderer.SubmitStatic(command, target.pass->GetID());
					}
					continue;
				}
			}

			const auto submitTerrainFoliage = [&]()
				{
					if (terrain.FoliageLayers.empty() || terrain.IsUsingProxyLod) return;
					const uint64 cfgHash = TerrainUtility::ComputeFoliageConfigHash(terrain);
					if (terrain.IsFoliageDirty || terrain.FoliageConfigHash != cfgHash)
					{
						TerrainUtility::GenerateFoliageInstances(terrain, terrain.FoliageInstances);
						terrain.FoliageConfigHash = cfgHash;
						terrain.IsFoliageDirty = false;
					}
					if (terrain.FoliageInstances.empty()) return;

					std::optional<std::array<vec3, TerrainComponent::MaxLayers>> grassLayerColors;
					for (std::size_t idx = 0; idx < terrain.FoliageInstances.size(); ++idx)
					{
						const auto& inst = terrain.FoliageInstances[idx];
						if (inst.LayerIndex >= terrain.FoliageLayers.size()) continue;
						const auto& layer = terrain.FoliageLayers[inst.LayerIndex];
						if (!layer.Enabled) continue;
						const bool grassCard = layer.CardPreset != ETerrainFoliageCardPreset::None;
						Mesh* foliageMesh = grassCard ? EnsureFoliageCardMesh(layer.CardPreset) : layer.MeshHandle.Get();
						MaterialInterface* foliageMat = layer.MaterialHandle.Get();
						if (!foliageMesh || !foliageMat) continue;

						const mat4 instWorld = worldTransform.worldMatrix * BuildFoliageLocalMatrix(inst);
						const vec3 instPos = vec3(instWorld[3]);
						const bool hasCullDistance = std::isfinite(layer.CullDistance) && layer.CullDistance > 0.0f;
						const f32 cullDistSq = hasCullDistance ? layer.CullDistance * layer.CullDistance : (std::numeric_limits<f32>::max)();
						const EBlendMode blendMode = foliageMat->GetBlendMode();
						const bool writesGBuffer = blendMode == EBlendMode::Opaque || blendMode == EBlendMode::Masked;
						if (grassCard && !writesGBuffer) continue;

						vec4 treeWindShape(0.0f);
						if (!grassCard && layer.EnableTreeWind && writesGBuffer)
						{
							const f32 minY = foliageMesh->GetMin().y;
							const f32 height = foliageMesh->GetMax().y - minY;
							if (std::isfinite(height) && height > 1e-4f)
								treeWindShape = vec4(minY, 1.0f / height, 0.0f, 0.0f);
						}
						const f32 fadeWidth = hasCullDistance && writesGBuffer && std::isfinite(layer.FadeDistance)
							? std::clamp(layer.FadeDistance, 0.0f, layer.CullDistance) : 0.0f;
						const f32 fadeStart = layer.CullDistance - fadeWidth;
						f32 grassRootColor = 0.0f;

						for (const TargetPassEntry& target : targetPasses)
						{
							if (!target.pass->IsAcceptsBlendMode(blendMode)) continue;
							f32 distanceFade = 0.0f;
							if (target.hasLODCamera || target.hasCamera)
							{
								const vec3 refPos = target.hasLODCamera ? target.lodCamera.cameraPosition : target.camera.cameraPosition;
								const vec3 diff = instPos - refPos;
								const f32 distanceSq = glm::dot(diff, diff);
								if (distanceSq > cullDistSq) continue;
								if (fadeWidth > 0.0f && distanceSq > fadeStart * fadeStart)
									distanceFade = std::clamp(1.0f - (layer.CullDistance - std::sqrt(distanceSq)) / fadeWidth, 0.0f, 1.0f);
							}

							if (grassCard && grassRootColor == 0.0f)
							{
								if (!grassLayerColors)
								{
									grassLayerColors.emplace();
									for (uint32 i = 0; i < TerrainComponent::MaxLayers; ++i)
										(*grassLayerColors)[i] = GetFoliageTerrainLayerColor(terrain, i);
								}
								const vec3 tint = TerrainUtility::SampleFoliageRootColor(terrain, inst.LocalPosition, *grassLayerColors);
								grassRootColor = static_cast<f32>(glm::packUnorm4x8(vec4(tint, 0.0f)) + 1u);
							}

							StaticDrawCommand cmd;
							cmd.mesh = foliageMesh;
							cmd.material = foliageMat;
							cmd.worldMatrix = instWorld;
							cmd.objectId = { sceneHash, entityId, 0x10000u + static_cast<uint32>(idx) };
							cmd.pickingId = pickingId;
							cmd.receiveDecals = false;
							cmd.distanceFade = distanceFade;
							cmd.foliageData = treeWindShape.y > 0.0f ? -1.0f : grassRootColor;
							cmd.customData = treeWindShape;
							renderer.SubmitStatic(cmd, target.pass->GetID());
						}
					}
				};

			const bool useChunks = terrain.EnableChunkLOD && terrain.ChunkCountPerAxis > 1 && terrain.Resolution > 1 && !terrain.Chunks.empty();
			if (useChunks)
			{
				if (terrain.ChunkBoundsDirty || terrain.BuiltChunkMaxHeight != terrain.MaxHeight)
					UpdateTerrainChunkBounds(terrain);

				// 1단계: 프레임당 청크별 1회 월드 AABB 및 통합 스트리밍 로드/언로드 판정.
				// 다중 뷰포트(Scene/Game/Shadow) 중 어느 한 참조 카메라라도 로드 범위 안이면 청크를 유지해 스래싱을 막는다.
				std::vector<BoundingBox> chunkWorldBounds(terrain.Chunks.size());
				std::vector<bool> chunkBoundsValid(terrain.Chunks.size(), false);
				for (std::size_t chunkIndex = 0; chunkIndex < terrain.Chunks.size(); ++chunkIndex)
				{
					auto& chunk = terrain.Chunks[chunkIndex];
					if (!TerrainUtility::ComputeChunkWorldBounds(chunk.LocalBounds, worldTransform.worldMatrix, chunkWorldBounds[chunkIndex]))
						continue;
					chunkBoundsValid[chunkIndex] = true;

					f32 minRefDistance = (std::numeric_limits<f32>::max)();
					bool anyRefCamera = false;
					for (const TargetPassEntry& target : targetPasses)
					{
						if (!target.pass->IsAcceptsBlendMode(material->GetBlendMode())) continue;
						if (!target.hasLODCamera && !target.hasCamera) continue;
						const vec3 refPos = target.hasLODCamera ? target.lodCamera.cameraPosition : target.camera.cameraPosition;
						const f32 dist = TerrainUtility::ComputeDistanceToBoundingBox(refPos, chunkWorldBounds[chunkIndex]);
						minRefDistance = (std::min)(minRefDistance, dist);
						anyRefCamera = true;
					}

					if (anyRefCamera)
					{
						chunk.IsLoaded = TerrainUtility::ShouldChunkBeLoaded(minRefDistance, chunk.IsLoaded,
							terrain.StreamingLoadDistance, terrain.LODHysteresis);
					}
					else if (terrain.StreamingLoadDistance <= 0.0f)
					{
						chunk.IsLoaded = true;
					}

					if (!chunk.IsLoaded)
					{
						chunk.LodMeshes = {};
						chunk.CurrentLOD = TerrainComponent::MaxLODLevels;
						chunk.PassLODs.clear();
					}
				}

				// 2단계: 패스별 독립 프러스텀 컬링 및 패스별 LOD 히스테리시스 평가·제출.
				bool recordedPrimaryStats = false;
				terrain.ChunkStats = {};
				terrain.ChunkStats.TotalChunks = static_cast<uint32>(terrain.Chunks.size());

				for (const TargetPassEntry& target : targetPasses)
				{
					if (!target.pass->IsAcceptsBlendMode(material->GetBlendMode())) continue;

					const bool applyFrustumCull = !target.isShadow && target.hasCamera;
					const Frustum frustum = applyFrustumCull ? FrustumCuller::ExtractFrustum(target.camera.viewProjMatrix) : Frustum{};
					const bool hasRefCamera = target.hasLODCamera || target.hasCamera;
					const vec3 refCameraPos = target.hasLODCamera ? target.lodCamera.cameraPosition : target.camera.cameraPosition;
					const uint64 passKey = static_cast<uint64>(target.pass->GetID());
					const bool isPrimaryPass = !target.isShadow && !recordedPrimaryStats;

					TerrainChunkStats passStats{};
					passStats.TotalChunks = static_cast<uint32>(terrain.Chunks.size());

					for (std::size_t chunkIndex = 0; chunkIndex < terrain.Chunks.size(); ++chunkIndex)
					{
						if (!chunkBoundsValid[chunkIndex]) continue;
						auto& chunk = terrain.Chunks[chunkIndex];
						const BoundingBox& worldBounds = chunkWorldBounds[chunkIndex];

						if (!chunk.IsLoaded)
						{
							++passStats.UnloadedChunks;
							continue;
						}
						++passStats.LoadedChunks;

						// 그림자 패스는 카메라 시야 밖 지형도 그림자를 드리워야 하므로 카메라 프러스텀 컬링을 건너뛴다.
						if (applyFrustumCull && !TerrainUtility::IsChunkVisibleInFrustum(frustum, worldBounds))
						{
							++passStats.CulledChunks;
							continue;
						}

						const uint32 prevPassLod = chunk.GetPassLOD(passKey, TerrainComponent::MaxLODLevels);
						uint32 lod = prevPassLod < TerrainComponent::MaxLODLevels ? prevPassLod : 0u;
						if (hasRefCamera)
						{
							const f32 distance = TerrainUtility::ComputeDistanceToBoundingBox(refCameraPos, worldBounds);
							lod = TerrainUtility::SelectChunkLOD(distance, prevPassLod,
								terrain.LOD0Distance, terrain.LOD1Distance, terrain.LOD2Distance, terrain.LODHysteresis);
							chunk.SetPassLOD(passKey, lod);
						}
						if (isPrimaryPass)
							chunk.CurrentLOD = lod;

						const std::shared_ptr<Mesh> chunkMesh = EnsureChunkLodMesh(terrain, chunk, lod);
						if (!chunkMesh) continue;

						StaticDrawCommand command;
						command.mesh = chunkMesh.get();
						command.material = material;
						command.worldMatrix = worldTransform.worldMatrix;
						command.objectId = { sceneHash, entityId, static_cast<uint32>(chunkIndex + 1u) };
						command.motionStamp = CombineMotionStamp(baseMotionStamp, lod);
						command.pickingId = pickingId;
						command.worldBounds = worldBounds;
						command.heightfield = baseHeightfield;
						command.heightfield->gridMesh = chunkMesh;

						renderer.SubmitStatic(command, target.pass->GetID());
						++passStats.VisibleChunks;
						++passStats.LodChunkCounts[lod];
					}

					if (isPrimaryPass)
					{
						terrain.ChunkStats = passStats;
						recordedPrimaryStats = true;
					}
				}

				m_LastFrameStats.TotalChunks += terrain.ChunkStats.TotalChunks;
				m_LastFrameStats.LoadedChunks += terrain.ChunkStats.LoadedChunks;
				m_LastFrameStats.VisibleChunks += terrain.ChunkStats.VisibleChunks;
				m_LastFrameStats.CulledChunks += terrain.ChunkStats.CulledChunks;
				m_LastFrameStats.UnloadedChunks += terrain.ChunkStats.UnloadedChunks;
				for (uint32 i = 0; i < TerrainComponent::MaxLODLevels; ++i)
					m_LastFrameStats.LodChunkCounts[i] += terrain.ChunkStats.LodChunkCounts[i];
				submitTerrainFoliage();
				continue;
			}

			// ── 단일 GridMesh 폴백 경로 (EnableChunkLOD == false 또는 ChunkCountPerAxis <= 1) ──
			Mesh* mesh = terrain.GridMesh.get();
			if (!mesh || static_cast<uint64>(mesh->GetVertexCount()) != axisCount * axisCount)
				continue;

			if (mesh->GetMin().x != -terrain.Width * 0.5f || mesh->GetMax().x != terrain.Width * 0.5f ||
				mesh->GetMin().z != -terrain.Length * 0.5f || mesh->GetMax().z != terrain.Length * 0.5f)
				continue;

			StaticDrawCommand command;
			command.mesh = mesh;
			command.material = material;
			command.worldMatrix = worldTransform.worldMatrix;
			// 월드 행렬만 움직이는 지형의 모션 벡터를 위한 번호. 씬마다 엔티티 번호가 겹치므로 씬 주소로 구분한다(MeshRenderSystem과 같다).
			command.objectId = { sceneHash, entityId };
			command.motionStamp = baseMotionStamp;
			command.pickingId = pickingId;
			BoundingBox localBounds{};
			BoundingBox worldBounds{};
			if (TerrainUtility::ComputeChunkLocalBounds(terrain, 0, terrain.Resolution, 0, terrain.Resolution, localBounds) &&
				TerrainUtility::ComputeChunkWorldBounds(localBounds, worldTransform.worldMatrix, worldBounds))
			{
				command.worldBounds = worldBounds;
			}
			command.heightfield = baseHeightfield;
			command.heightfield->gridMesh = terrain.GridMesh;

			terrain.ChunkStats = { 1u, 1u, 1u, 0u, 0u, { 1u, 0u, 0u, 0u } };
			m_LastFrameStats.TotalChunks += 1u;
			m_LastFrameStats.LoadedChunks += 1u;
			m_LastFrameStats.VisibleChunks += 1u;
			m_LastFrameStats.LodChunkCounts[0] += 1u;

			for (const TargetPassEntry& target : targetPasses)
			{
				if (!target.pass->IsAcceptsBlendMode(material->GetBlendMode())) continue;
				renderer.SubmitStatic(command, target.pass->GetID());
			}
			submitTerrainFoliage();
		}
	}
}

void TerrainSystem::UpdateTerrainSplatmap(TerrainComponent& terrain)
{
	if (!terrain.IsSplatDirty || !terrain.SplatmapTexture) return;
	RHI* rhi = Renderer::Get().GetRHI();
	if (!rhi) return;

	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TerrainUtility::TryGetGridLayout(terrain.Resolution, axisCount, sampleCount) ||
		terrain.SplatData.size() != sampleCount * 4)
		return;

	const PixelRect fullRegion{ 0, 0, axisCount, axisCount };
	PixelRect region = terrain.SplatDirtyRegion.value_or(fullRegion);
	if (region.IsEmpty() || region.maxX > axisCount || region.maxY > axisCount)
		region = fullRegion;

	const bool isFullUpload = region.minX == 0 && region.minY == 0 &&
		region.maxX == axisCount && region.maxY == axisCount;

	const auto uploadPlane = [&](RHITexture* texture, const std::vector<uint8>& planeData) -> bool
		{
			RHITextureDesc desc{};
			desc.width = region.Width();
			desc.height = region.Height();
			desc.format = ETextureFormat::R8G8B8A8_UNORM;
			desc.dimension = ETextureDimension::Texture2D;
			desc.usage = ETextureUsage::Sampler;
			desc.dataSize = static_cast<uint32>(static_cast<uint64>(desc.width) * desc.height * 4u);

			std::vector<uint8> subData;
			if (isFullUpload)
			{
				desc.data = const_cast<uint8*>(planeData.data());
			}
			else
			{
				subData.resize(desc.dataSize);
				const std::size_t rowBytes = static_cast<std::size_t>(desc.width) * 4u;
				for (uint32 row = 0; row < desc.height; ++row)
				{
					const std::size_t srcOffset = (static_cast<std::size_t>(region.minY + row) * axisCount + region.minX) * 4u;
					std::copy_n(planeData.data() + srcOffset, rowBytes, subData.data() + static_cast<std::size_t>(row) * rowBytes);
				}
				desc.data = subData.data();
			}
			return IsSuccess(rhi->UploadTextureData(texture, desc, region.minX, region.minY));
		};

	bool uploaded = uploadPlane(terrain.SplatmapTexture.get(), terrain.SplatData);
	// 레이어 4~7도 같은 영역으로 함께 올린다(페인트는 두 평면을 한 번에 바꾼다).
	if (uploaded && terrain.SplatmapExtraTexture && terrain.SplatDataExtra.size() == terrain.SplatData.size())
		uploaded = uploadPlane(terrain.SplatmapExtraTexture.get(), terrain.SplatDataExtra);

	if (uploaded)
	{
		terrain.IsSplatDirty = false;
		terrain.SplatDirtyRegion.reset();
	}
}

void TerrainSystem::UpdateTerrainHoleMask(TerrainComponent& terrain)
{
	if (!terrain.IsAttributeDirty || !terrain.HoleMaskTexture) return;
	RHI* rhi = Renderer::Get().GetRHI();
	if (!rhi) return;
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TerrainUtility::TryGetGridLayout(terrain.Resolution, axisCount, sampleCount) ||
		terrain.AttributeData.size() != sampleCount)
		return;

	const PixelRect fullRegion{ 0, 0, axisCount, axisCount };
	PixelRect region = terrain.AttributeDirtyRegion.value_or(fullRegion);
	if (region.IsEmpty() || region.maxX > axisCount || region.maxY > axisCount)
		region = fullRegion;

	const uint8 holeAttr = static_cast<uint8>(ETerrainAttribute::Hole);
	std::vector<uint8> holeMask(static_cast<std::size_t>(region.Width()) * region.Height());
	for (uint32 row = 0; row < region.Height(); ++row)
	{
		const std::size_t srcRow = static_cast<std::size_t>(region.minY + row) * axisCount + region.minX;
		const std::size_t dstRow = static_cast<std::size_t>(row) * region.Width();
		for (uint32 col = 0; col < region.Width(); ++col)
			holeMask[dstRow + col] = (terrain.AttributeData[srcRow + col] == holeAttr) ? 255u : 0u;
	}

	RHITextureDesc desc{};
	desc.width = region.Width();
	desc.height = region.Height();
	desc.format = ETextureFormat::R8_UNORM;
	desc.dimension = ETextureDimension::Texture2D;
	desc.usage = ETextureUsage::Sampler;
	desc.data = holeMask.data();
	desc.dataSize = static_cast<uint32>(holeMask.size());
	if (IsSuccess(rhi->UploadTextureData(terrain.HoleMaskTexture.get(), desc, region.minX, region.minY)))
	{
		terrain.IsAttributeDirty = false;
		terrain.AttributeDirtyRegion.reset();
	}
}