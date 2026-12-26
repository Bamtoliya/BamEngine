#include "TerrainSystem.h"
#include "JobSystem.h"
#include "Scene.h"
#include "ComponentEnable.h"
#include "TerrainComponent.h"
#include "FoliageAppearance.h"
#include "WaterBodyComponent.h"
#include "OceanClipmapMesh.h"
#include "WaterSurface.h"
#include "ShallowWaterSolver.h"
#include "ParticleFluidVolumeComponent.h"
#include "SceneEnvironment.h"
#include "BuoyancyComponent.h"
#include "RigidBodyComponent.h"
#include "SplineComponent.h"
#include "WorldComponents.h"
#include "TerrainUtility.h"
#include "TerrainDataFile.h"
#include "ResourceManager.h"
#include "ResourceStreamer.h"
#include "MaterialInstance.h"
#include "Renderer.h"
#include "RaytracingSceneManager.h"
#include "ConsoleRegistry.h"
#include "FoliageRenderData.h"
#include "MeshWinding.h"
#include "RenderPass.h"
#include "RenderTargetManager.h"
#include "LightManager.h"
#include "Collision.h"
#include "PickingManager.h"
#include "Texture.h"
#include "MotionHistory.h"
#include "FrustumCuller.h"
#include "PlatformPath.h"
#include "SystemManager.h"
#include "RuntimeSystemRegistry.h"
#include "Functions.h"
#include <atomic>
#include <chrono>
#include <map>
#include <optional>
#include <glm/gtc/color_space.hpp>
#include <glm/gtc/packing.hpp>

namespace
{
	// 코어 RuntimeSystemManifest에 직접 결합하지 않고 World 슬롯(Audio와 Physics 사이)에 자가 등록한다.
	const Engine::ScopedRuntimeSystemRegistrar s_TerrainSystemRegistrar([]()
	{
		Engine::RuntimeSystemRegistration reg;
		reg.Name = "TerrainSystem";
		reg.Owner = "com.bam.terrain";
		reg.Slot = Engine::ERuntimeSystemSlot::World;
		reg.Priority = 0;
		reg.TargetMask = static_cast<uint8>(Engine::ERuntimeSystemTarget::All);
		reg.TypeIndex = std::type_index(typeid(TerrainSystem));
		reg.Factory = [](Engine::SystemManager& manager) -> bool
		{
			return manager.AddSystem<TerrainSystem>();
		};
		return reg;
	}());

	uint64 NextFoliageGeneration()
	{
		static std::atomic<uint64> next{ 1u };
		uint64 generation = next.fetch_add(1u, std::memory_order_relaxed);
		if (generation == 0u) generation = next.fetch_add(1u, std::memory_order_relaxed);
		return generation;
	}

	// 카메라 반경(규칙의 최대 컬링 거리) 안 셀만 배치를 유지한다. 활성 셀이 바뀌면 FoliageInstances를 다시 잇고 true.
	bool UpdateFoliageCells(TerrainComponent& terrain, const mat4& world, const std::vector<vec3>& eyes, bool reset)
	{
		const f32 size = TerrainComponent::FoliageCellSize;
		const uint32 cellsX = (std::max)(1u, static_cast<uint32>(std::ceil(terrain.Width / size)));
		const uint32 cellsZ = (std::max)(1u, static_cast<uint32>(std::ceil(terrain.Length / size)));
		const std::size_t count = static_cast<std::size_t>(cellsX) * cellsZ;
		if (reset || terrain.FoliageCellActive.size() != count)
		{
			terrain.FoliageCellInstances.assign(count, {});
			terrain.FoliageCellActive.assign(count, 0u);
			terrain.FoliageCellDrawSources.assign(count, {});
			terrain.FoliageCellDrawBuilt.assign(count, 0u);
			reset = true;
		}
		else if (terrain.FoliageCellDrawSources.size() != count || terrain.FoliageCellDrawBuilt.size() != count)
		{
			terrain.FoliageCellDrawSources.assign(count, {});
			terrain.FoliageCellDrawBuilt.assign(count, 0u);
		}
		if (eyes.empty() && !reset) return false; // 카메라가 없는 프레임은 현재 셀을 유지한다.

		f32 radius = 0.0f;
		for (const auto& rule : terrain.FoliageLayers)
			if (rule.Enabled) radius = (std::max)(radius, GetFoliageAppearance(rule).CullDistance);
		// shortcut: 거리는 타일 로컬 XZ로 잰다. 타일 스케일이 1이 아니면 반경이 그만큼 어긋난다. 스케일된 타일이 생기면 월드 거리로 바꾼다.
		const mat4 toLocal = glm::inverse(world);
		std::vector<vec2> localEyes;
		for (const vec3& eye : eyes)
		{
			const vec3 p = vec3(toLocal * vec4(eye, 1.0f));
			localEyes.emplace_back(p.x + terrain.Width * 0.5f, p.z + terrain.Length * 0.5f);
		}

		bool changed = reset;
		struct PendingCell
		{
			std::size_t index = 0;
			f32 distance = 0.0f;
			vec4 rect{ 0.0f };
		};
		std::vector<PendingCell> pendingActivate;
		for (uint32 cz = 0; cz < cellsZ; ++cz)
		{
			for (uint32 cx = 0; cx < cellsX; ++cx)
			{
				const std::size_t index = static_cast<std::size_t>(cz) * cellsX + cx;
				const vec4 rect(cx * size, cz * size, (std::min)((cx + 1) * size, terrain.Width), (std::min)((cz + 1) * size, terrain.Length));
				f32 nearest = std::numeric_limits<f32>::max();
				for (const vec2& eye : localEyes)
				{
					const vec2 d = glm::max(glm::max(vec2(rect.x, rect.y) - eye, eye - vec2(rect.z, rect.w)), vec2(0.0f));
					nearest = (std::min)(nearest, glm::length(d));
				}
				const bool active = terrain.FoliageCellActive[index] != 0u;
				// 경계 왕복 시 반복 생성·삭제를 막기 위해 활성 셀은 1.5칸(48m) 여유를 두고 유지한다.
				const bool keep = nearest <= radius + (active ? size * 1.5f : 0.0f);
				if (keep && !active)
				{
					pendingActivate.push_back({ index, nearest, rect });
				}
				else if (!keep && active)
				{
					std::vector<TerrainFoliageInstance>().swap(terrain.FoliageCellInstances[index]);
					std::vector<std::shared_ptr<FoliageDrawSource>>().swap(terrain.FoliageCellDrawSources[index]);
					terrain.FoliageCellActive[index] = 0u;
					terrain.FoliageCellDrawBuilt[index] = 0u;
					changed = true;
				}
			}
		}
		if (!pendingActivate.empty())
		{
			std::sort(pendingActivate.begin(), pendingActivate.end(),
				[](const PendingCell& a, const PendingCell& b) { return a.distance < b.distance; });
			// 카메라 이동 시 스파이크를 막기 위해 프레임당 가까운 64m 셀 최대 1개만 생성한다.
			constexpr std::size_t maxNewCellsPerFrame = 1u;
			const std::size_t activateCount = (std::min)(pendingActivate.size(), maxNewCellsPerFrame);
			for (std::size_t i = 0; i < activateCount; ++i)
			{
				const auto& cell = pendingActivate[i];
				TerrainUtility::GenerateFoliageInstances(terrain, terrain.FoliageCellInstances[cell.index], &cell.rect);
				terrain.FoliageCellActive[cell.index] = 1u;
				terrain.FoliageCellDrawSources[cell.index].clear();
				terrain.FoliageCellDrawBuilt[cell.index] = 0u;
				changed = true;
			}
		}
		if (!changed) return false;

		std::size_t total = 0;
		for (const auto& cell : terrain.FoliageCellInstances) total += cell.size();
		terrain.FoliageInstances.clear();
		terrain.FoliageInstances.reserve(total);
		for (const auto& cell : terrain.FoliageCellInstances)
			terrain.FoliageInstances.insert(terrain.FoliageInstances.end(), cell.begin(), cell.end());
		return true;
	}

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

	uint8 EncodeTerrainAttributeMask(uint8 attr)
	{
		if (attr == static_cast<uint8>(ETerrainAttribute::Hole)) return 255u;
		if (attr == static_cast<uint8>(ETerrainAttribute::Water)) return 64u;
		return 0u;
	}

	void BuildHoleMaskBytes(const std::vector<uint8>& attributes, std::size_t sampleCount, std::vector<uint8>& outMask)
	{
		outMask.resize(sampleCount);
		for (std::size_t i = 0; i < sampleCount; ++i)
			outMask[i] = (i < attributes.size()) ? EncodeTerrainAttributeMask(attributes[i]) : 0u;
	}

	std::shared_ptr<Mesh> WrapOwnedMesh(Mesh* mesh)
	{
		if (!mesh) return nullptr;
		return std::shared_ptr<Mesh>(mesh, [](Mesh* value)
			{
				value->Free();
				delete value;
			});
	}

	MaterialInterface* GetDefaultTerrainWaterMaterial()
	{
		static ResourceHandle<MaterialInterface> waterMat;
		static bool requested = false;
		if (!requested)
		{
			requested = true;
			waterMat = ResourceManager::Get().GetResourceHandle<MaterialInterface>(L"Engine://Material/WaterMaterial.bammat.json");
			if (!waterMat.Get()) waterMat = ResourceManager::Get().GetResourceHandle<MaterialInterface>(L"Resources/Material/WaterMaterial.bammat.json");
			if (!waterMat.Get()) waterMat = ResourceHandle<MaterialInterface>(ResourceManager::Get().LoadFile(L"Engine://Material/WaterMaterial.bammat.json"));
		}
		return waterMat.Get();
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
			const uint32 flags = (ormhTexture ? 1u : 0u) | ((asset && asset->GetSettings().UseTriplanar) ? 2u : 0u) |
				((normalTexture && normalTexture->GetFormat() == ETextureFormat::BC5_RG_UNORM) ? 4u : 0u) |
				((asset && asset->GetSettings().UseStochasticTiling) ? 8u : 0u);
			draw.layerPbrParams[layer] = vec4(roughness, metallic, normalTexture ? 1.0f : 0.0f, static_cast<f32>(flags));
		}

		const f32 contrast = std::isfinite(terrain.HeightBlendContrast) ? std::clamp(terrain.HeightBlendContrast, 0.0f, 1.0f) : 0.25f;
		const f32 macroScale = std::isfinite(terrain.MacroTilingScale) ? std::clamp(terrain.MacroTilingScale, 0.05f, 1.0f) : 0.2f;
		const f32 macroStart = std::isfinite(terrain.MacroBlendStartDistance) ? (std::max)(0.0f, terrain.MacroBlendStartDistance) : 40.0f;
		const f32 macroEnd = std::isfinite(terrain.MacroBlendEndDistance) ? (std::max)(0.0f, terrain.MacroBlendEndDistance) : 140.0f;
		const f32 macroStrength = std::isfinite(terrain.MacroBlendStrength) ? std::clamp(terrain.MacroBlendStrength, 0.0f, 1.0f) : 0.5f;
		const f32 cliffStartDeg = std::isfinite(terrain.CliffStartSlopeDeg) ? std::clamp(terrain.CliffStartSlopeDeg, 0.0f, 89.0f) : 38.0f;
		const f32 cliffEndDeg = std::isfinite(terrain.CliffEndSlopeDeg) ? std::clamp((std::max)(cliffStartDeg + 0.1f, terrain.CliffEndSlopeDeg), 0.1f, 89.5f) : (std::max)(cliffStartDeg + 0.1f, 56.0f);
		const f32 cliffCosEnd = std::cos(glm::radians(cliffEndDeg));
		const f32 cliffCosStart = std::cos(glm::radians(cliffStartDeg));
		const f32 cliffLayer = (terrain.ApplyCliffLayer && terrain.CliffLayerIndex < TerrainComponent::MaxLayers)
			? static_cast<f32>(terrain.CliffLayerIndex) : -1.0f;
		draw.shadingParams = vec4(contrast, macroScale, macroStart, macroEnd);
		draw.shadingExtra = vec4(macroStrength, cliffCosEnd, cliffCosStart, cliffLayer);
	}
	// ColorBake 요청(WorldEnvironmentQualityPlan.md 3.3절): 굽기 입력이 바뀌면 키가 바뀌고 렌더러가 다시 굽는다.
	// 텍스처를 새로 만들면 포인터가, 제자리에서 갱신하면 ColorBakeDataVersion이 바뀐다.
	void RequestTerrainColorBake(TerrainComponent& terrain, HeightfieldDrawData& draw, const mat4& worldMatrix)
	{
		uint64 key = 14695981039346656037ULL;
		const auto mix = [&key](const void* data, std::size_t size)
			{
				const auto* bytes = static_cast<const uint8*>(data);
				for (std::size_t i = 0; i < size; ++i) key = (key ^ bytes[i]) * 1099511628211ULL;
			};
		const auto mixPointer = [&mix](const void* pointer) { mix(&pointer, sizeof(pointer)); };
		mixPointer(draw.heightmap.get());
		mixPointer(draw.splatmap.get());
		mixPointer(draw.splatmapExtra.get());
		mixPointer(draw.holeMask.get());
		mix(&terrain.ColorBakeDataVersion, sizeof(terrain.ColorBakeDataVersion));
		mix(&worldMatrix, sizeof(worldMatrix));
		mix(&draw.maxHeight, sizeof(draw.maxHeight));
		mix(&draw.cellSpacing, sizeof(draw.cellSpacing));
		for (uint32 layer = 0; layer < HeightfieldDrawData::MaxLayers; ++layer)
		{
			mixPointer(draw.layerTextures[layer]);
			mixPointer(draw.layerNormalTextures[layer]);
			mixPointer(draw.layerOrmhTextures[layer]);
		}
		mix(draw.layerTiling.data(), sizeof(draw.layerTiling));
		mix(draw.layerTints.data(), sizeof(draw.layerTints));
		mix(draw.layerPbrParams.data(), sizeof(draw.layerPbrParams));
		mix(&draw.shadingParams, sizeof(draw.shadingParams));
		mix(&draw.shadingExtra, sizeof(draw.shadingExtra));

		if (!terrain.ColorBake) terrain.ColorBake = std::make_shared<TerrainColorBake>();
		terrain.ColorBake->requestedKey.store(key == 0 ? 1 : key, std::memory_order_release);
		draw.colorBake = terrain.ColorBake;
	}

	vec3 GetFoliageTerrainLayerColor(const TerrainComponent& terrain, uint32 layer)
	{
		const vec3 fallback(DefaultLayerTints[layer]);
		const auto* asset = layer < terrain.Layers.size() ? terrain.Layers[layer].Layer.Get() : nullptr;
		const auto* albedo = asset ? asset->GetSettings().Albedo.Get() : nullptr;
		if (!albedo) return fallback;
		// 임포트가 보관한 평균색은 압축 알베도에도 있고, 원거리 지형(가장 작은 밉)의 색과 같다.
		if (const auto& average = albedo->GetAverageColor()) return vec3(*average);

		const auto& header = albedo->GetCachedHeader();
		const bool bgra = header.format == ETextureFormat::B8G8R8A8_UNORM || header.format == ETextureFormat::B8G8R8A8_UNORM_SRGB;
		const bool srgb = header.format == ETextureFormat::R8G8B8A8_UNORM_SRGB || header.format == ETextureFormat::B8G8R8A8_UNORM_SRGB;
		// 평균색이 없는 옛 .bamtex와 PNG는 CPU RGBA8/BGRA8만 읽는다. 압축 형식은 다시 임포트해야 평균색을 얻는다.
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
	job.Future = JobSystem::Get().DispatchIOAsync([resolved]() -> std::optional<TerrainDataContent>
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

bool TerrainSystem::BuildFoliageDrawSourcesForInstances(TerrainComponent& terrain, const mat4& world,
	std::span<const TerrainFoliageInstance> instances, std::size_t pickingIndexBase, std::size_t totalTileInstanceCount,
	std::vector<std::shared_ptr<FoliageDrawSource>>& outSources, bool& outLoadedPending)
{
	outSources.clear();
	if (instances.empty())
		return true;
	bool loadedPending = false;
	bool modelsReady = true;
	const auto ensureResource = [&](Resource* resource)
		{
			if (!resource) return false;
			const bool pending = resource->IsPending();
			if (resource->EnsureResident() != EResult::Success) return false;
			loadedPending |= pending;
			return true;
		};
	struct VariantDraw
	{
		std::vector<FoliagePartInstanceTarget> targets;
		std::size_t instanceCount = 0;
		f32 radius = 0.0f;
		bool grass = false;
		bool treeWind = false;
		vec2 clumpVariation{ 0.0f }; // 잔디 CustomData.zw: 마른 정도, 밝기 폭
	};
	std::vector<std::vector<VariantDraw>> layerDraws(terrain.FoliageLayers.size());
	for (std::size_t i = 0; i < terrain.FoliageLayers.size(); ++i)
		layerDraws[i].resize((std::max)(std::size_t{ 1 }, GetFoliageAppearance(terrain.FoliageLayers[i]).ModelVariants.size()));

	for (const auto& instance : instances)
	{
		if (instance.LayerIndex < layerDraws.size() && instance.VariantIndex < layerDraws[instance.LayerIndex].size())
			++layerDraws[instance.LayerIndex][instance.VariantIndex].instanceCount;
	}
	std::optional<std::array<vec3, TerrainComponent::MaxLayers>> grassLayerColors;
	uint32 motionBase = 0u;
	const std::size_t instanceCount = (std::max)(totalTileInstanceCount, pickingIndexBase + instances.size());
	const bool motionIdsValid = instanceCount <= FoliageMaxExactInstanceCount &&
		TryGetFoliageMotionBase(0u, static_cast<uint32>(instanceCount), motionBase);
	if (!motionIdsValid && instanceCount != 0u)
		ENGINE_LOG_WARN("Foliage instance count {} exceeds the motion ID capacity; motion tracking is disabled.", instanceCount);

	for (std::size_t i = 0; i < terrain.FoliageLayers.size(); ++i)
	{
		const auto& rule = terrain.FoliageLayers[i];
		if (!rule.Enabled || (rule.UseFoliageType && !GetFoliageType(rule))) continue;
		const auto layer = GetFoliageAppearance(rule);
		for (auto& draw : layerDraws[i])
		{
			draw.grass = layer.ModelHandle.GetRawHandle().IsValid() ? IsFoliageModelGrass(layer)
				: layer.CardPreset != ETerrainFoliageCardPreset::None;
			draw.treeWind = layer.EnableTreeWind;
			draw.clumpVariation = GetGrassClumpVariation(layer);
		}
		if (layer.ModelHandle.GetRawHandle().IsValid())
		{
			auto* model = layer.ModelHandle.Get();
			if (!ensureResource(model))
			{
				modelsReady = false;
				ENGINE_LOG_WARN("Foliage model is unavailable for layer {}.", i);
				continue;
			}
			for (std::size_t variantIndex = 0; variantIndex < layerDraws[i].size(); ++variantIndex)
			{
				auto& draw = layerDraws[i][variantIndex];
				if (draw.instanceCount == 0) continue;

				const auto* variant = layer.ModelVariants.empty() ? nullptr : &layer.ModelVariants[variantIndex];
				const std::wstring_view root = variant ? std::wstring_view(variant->ModelRoot) : std::wstring_view{};
				const auto& billboardMaterial = variant ? variant->BillboardMaterialHandle : layer.BillboardMaterialHandle;
				std::vector<ModelRenderPart> parts;
				if ((variant && root.empty()) || model->BuildRenderParts(parts, root) != EResult::Success)
				{
					modelsReady = false;
					ENGINE_LOG_WARN("Foliage model parts could not be resolved for layer {}, variant {}.", i, variantIndex);
					continue;
				}
				const bool authoredLod2 = variant && variant->UseAuthoredLod2;
				if (authoredLod2 && (parts.size() != 1u || !parts[0].LOD2Mesh || !parts[0].LOD2MaterialHandle))
				{
					modelsReady = false;
					ENGINE_LOG_WARN("Missing or ambiguous authored LOD2 attachment for layer {}, variant {}.", i, variantIndex);
					continue;
				}
				const auto ensureMaterial = [&](MaterialInterface* material)
					{
						if (!ensureResource(material)) return false;
						if (auto* instance = dynamic_cast<MaterialInstance*>(material))
							return ensureResource(instance->GetBaseMaterial());
						return true;
					};
				const bool hasOverride = layer.MaterialHandle.GetRawHandle().IsValid();
				bool ready = true;
				for (const auto& part : parts)
				{
					ready = ensureResource(part.MeshHandle.Get()) && ready;
					if (part.LOD1Mesh.GetRawHandle().IsValid())
						ready = ensureResource(part.LOD1Mesh.Get()) && ready;
					if (authoredLod2)
					{
						ready = ensureResource(part.LOD2Mesh.Get()) && ready;
						ready = ensureMaterial(part.LOD2MaterialHandle.Get()) && ready;
					}
					ready = ensureMaterial(hasOverride ? layer.MaterialHandle.Get() : part.MaterialHandle.Get()) && ready;
				}
				ResourceHandle<Mesh> billboardMesh;
				if (!authoredLod2 && billboardMaterial.GetRawHandle().IsValid())
				{
					billboardMesh = ResourceManager::Get().GetResourceHandle<Mesh>(L"QuadMesh");
					ready = ensureMaterial(billboardMaterial.Get()) && ready;
					ready = ensureResource(billboardMesh.Get()) && ready;
				}
				if (!ready)
				{
					modelsReady = false;
					ENGINE_LOG_WARN("Foliage model resources are unavailable for layer {}, variant {}.", i, variantIndex);
					continue;
				}
				std::vector<FoliagePartInstanceTarget> targets;
				f32 radius = 0.0f;
				const uint32 count = instanceCount <= FoliageMaxExactInstanceCount
					? static_cast<uint32>(instanceCount) : FoliageMaxExactInstanceCount + 1u;
				const EResult result = TerrainUtility::BuildFoliageModelDrawSources(
					*model, rule, billboardMesh, world, count, targets, radius, variant);
				if (result != EResult::Success)
				{
					modelsReady = false;
					ENGINE_LOG_WARN("Foliage model source preparation failed for layer {}, variant {}: result={}.",
						i, variantIndex, static_cast<int>(result));
					continue;
				}
				for (const auto& target : targets)
				{
					for (uint32 lod = 0; lod < target.source->lodCount; ++lod)
					{
						const auto* mesh = target.source->meshes[lod];
						if (target.source->authoredLod2 && lod == 2u && !mesh->GetMaterialBuffer())
							ready = false;
						if (!mesh->GetPositionBuffer() || (mesh->GetIndexCount() > 0u && !mesh->GetIndexBuffer()))
							ready = false;
					}
				}
				if (!ready)
				{
					modelsReady = false;
					ENGINE_LOG_WARN("Foliage model GPU buffers are unavailable for layer {}, variant {}.", i, variantIndex);
					continue;
				}
				draw.radius = radius;
				draw.targets = std::move(targets);
			}
			continue;
		}
		if (!layer.ModelVariants.empty()) continue;
		const bool grass = layer.CardPreset != ETerrainFoliageCardPreset::None;
		Mesh* base = grass ? EnsureFoliageCardMesh(layer.CardPreset) : layer.MeshHandle.Get();
		auto* material = layer.MaterialHandle.Get();
		if (!base || !material || base->IsSkinned()) continue;

		const auto blend = material->GetBlendMode();
		const bool deferred = blend == EBlendMode::Opaque || blend == EBlendMode::Masked;
		if (grass && !deferred) continue;
		auto source = std::make_shared<FoliageDrawSource>();
		source->motionInstanceCount = 0u;
		if (motionIdsValid)
		{
			source->motionIdBase = motionBase;
			source->motionInstanceCount = static_cast<uint32>(instanceCount);
		}
		source->meshes[0] = base;
		source->materials[0] = material;
		source->mirrored = IsMirroredTransform(world);
		const f32 maxDistance = std::isfinite(layer.CullDistance) ? (std::max)(0.0f, layer.CullDistance) : 0.0f;
		const f32 width = deferred && std::isfinite(layer.FadeDistance) ? std::clamp(layer.FadeDistance, 0.0f, maxDistance) : 0.0f;
		source->range = vec2(maxDistance, maxDistance - width);
		// 카드는 StartDistance부터 FadeDistance 폭으로 디더링하며 나타나, 가까운 모델 풀과 겹쳐 교체된다.
		f32 start = grass && std::isfinite(layer.StartDistance) ? (std::max)(0.0f, layer.StartDistance) : 0.0f;
		if (maxDistance > 0.0f) start = (std::min)(start, source->range.y);
		if (start > 0.0f)
		{
			source->minDistance = start;
			source->billboardFadeInEnd = maxDistance > 0.0f ? (std::min)(start + width, source->range.y) : start + width;
		}

		const f32 limit = maxDistance > 0.0f ? source->range.y : (std::numeric_limits<f32>::max)();
		const bool useTreeLods = !grass && deferred && material->GetDomain() == EMaterialDomain::Surface;
		const auto canAddLod = [limit](f32 distance) { return std::isfinite(distance) && distance > 0.0f && distance < limit; };
		if (useTreeLods && canAddLod(layer.Lod1Distance))
		{
			auto* lod = layer.Lod1MeshHandle.Get();
			if (lod && !lod->IsSkinned() && lod->GetPositionBuffer())
			{
				source->meshes[1] = lod;
				source->materials[1] = material;
				source->transition.x = layer.Lod1Distance;
				source->lodCount = 2;
			}
		}

		const vec3 baseMin = base->GetMin();
		const vec3 baseMax = base->GetMax();
		const f32 height = baseMax.y - baseMin.y;
		const f32 halfWidth = glm::length(vec2((std::max)(std::abs(baseMin.x), std::abs(baseMax.x)),
			(std::max)(std::abs(baseMin.z), std::abs(baseMax.z))));
		if (useTreeLods && canAddLod(layer.BillboardDistance) && layer.BillboardDistance > source->transition.x &&
			std::isfinite(height) && height > 1e-4f && std::isfinite(halfWidth) && halfWidth > 1e-4f)
		{
			auto* billboard = layer.BillboardMaterialHandle.Get();
			if (billboard && billboard->GetBlendMode() == EBlendMode::Masked && billboard->GetDomain() == EMaterialDomain::Surface)
			{
				const auto quad = ResourceManager::Get().GetResourceHandle<Mesh>(L"QuadMesh");
				if (auto* mesh = quad.Get(); mesh && mesh->GetPositionBuffer())
				{
					const uint32 lod = source->lodCount++;
					source->meshes[lod] = mesh;
					source->materials[lod] = billboard;
					source->transition[(lod - 1u) * 2u] = layer.BillboardDistance;
					source->mode[lod] = -4.0f;
					source->shape[lod] = vec4(baseMin.y, height, halfWidth, 0.0f);
				}
			}
		}

		const f32 crossFade = std::isfinite(layer.LodCrossFadeDistance) ? (std::max)(0.0f, layer.LodCrossFadeDistance) : 0.0f;
		f32 radius = 0.0f;
		bool hasWpo = false;
		for (uint32 lod = 0; lod < source->lodCount; ++lod)
		{
			if (lod + 1u < source->lodCount)
			{
				const f32 start = source->transition[lod * 2u];
				const f32 endLimit = lod + 2u < source->lodCount ? source->transition[(lod + 1u) * 2u] : limit;
				source->transition[lod * 2u + 1u] = start + (std::min)(crossFade, endLimit - start);
			}
			hasWpo |= !source->materials[lod]->GetShaderGraphPath().empty();
			if (source->mode[lod] == -4.0f)
			{
				radius = (std::max)(radius, std::abs(baseMin.y) + height + halfWidth);
				continue;
			}
			const vec3 low = source->meshes[lod]->GetMin();
			const vec3 high = source->meshes[lod]->GetMax();
			radius = (std::max)(radius, glm::length(glm::max(glm::abs(low), glm::abs(high))));
			const f32 modelHeight = high.y - low.y;
			if (useTreeLods && std::isfinite(modelHeight) && modelHeight > 1e-4f)
			{
				const uint32 modes = (layer.EnableTreeWind ? 1u : 0u) | (layer.UseSphericalCanopyNormals ? 2u : 0u);
				const vec3 center = (low + high) * 0.5f;
				if (modes != 0u)
				{
					source->mode[lod] = -static_cast<f32>(modes);
					source->shape[lod] = vec4(low.y, 1.0f / modelHeight, center.x, center.z);
				}
			}
		}
		auto& draw = layerDraws[i].front();
		draw.radius = hasWpo || !std::isfinite(radius) || radius <= 0.0f ? -1.0f : radius;
		draw.targets.push_back({ std::move(source), mat4(1.0f) });
	}

	for (std::size_t i = 0; i < layerDraws.size(); ++i)
	{
		const auto appearance = GetFoliageAppearance(terrain.FoliageLayers[i]);
		// 거리 솎기는 잔디 카드와 모델 식생에만 쓴다(단일 메시 나무 제외). 모델의 모든 부품·빌보드는 같은 인스턴스 중심으로
		// 난수를 정하므로 함께 남거나 함께 빠진다.
		const bool model = appearance.ModelHandle.GetRawHandle().IsValid();
		const f32 falloff = std::isfinite(appearance.DensityFalloffDistance) ? (std::max)(0.0f, appearance.DensityFalloffDistance) : 0.0f;
		for (auto& draw : layerDraws[i])
		{
			for (auto& target : draw.targets)
			{
				if (draw.grass || model) target.source->densityFalloffDistance = falloff;
				ApplyFoliageShadowPolicy(*target.source, appearance.CastShadows, appearance.ShadowDistance);
				target.source->instances.reserve(draw.instanceCount);
				outSources.push_back(target.source);
			}
		}
	}

	bool invalidFoliageTransformReported = false;
	for (std::size_t index = 0; index < instances.size(); ++index)
	{
		const auto& inst = instances[index];
		if (inst.LayerIndex >= layerDraws.size() || inst.VariantIndex >= layerDraws[inst.LayerIndex].size()) continue;
		const auto& draw = layerDraws[inst.LayerIndex][inst.VariantIndex];
		if (draw.targets.empty()) continue;
		const bool grass = draw.grass;
		f32 grassRootColor = 0.0f;
		if (grass)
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

		FoliageGpuInstance entry{};
		auto& matrix = entry.instance.worldMatrix;
		matrix = world * BuildFoliageLocalMatrix(inst);
		entry.instance.pickingData = vec4(static_cast<f32>(pickingIndexBase + index), 1.0f, 0.0f, grassRootColor);
		entry.instance.customData = grass ? vec4(0.0f, 0.0f, draw.clumpVariation) : vec4(0.0f);
		const vec3 center(matrix[3]);
		const f32 radius = draw.radius;
		const f32 scale = std::sqrt(glm::dot(vec3(matrix[0]), vec3(matrix[0])) +
			glm::dot(vec3(matrix[1]), vec3(matrix[1])) + glm::dot(vec3(matrix[2]), vec3(matrix[2])));
		// foliageWind.hlsli: strength <= 2, gust gain <= 3, turbulence <= 1.
		// Tree displacement <= 6 * (0.85 + 0.22 * length(float2(1, 0.45))) < 6.55 world units.
		constexpr f32 windPadding = 8.0f;
		const f32 worldRadius = radius * scale + ((grass || draw.treeWind) ? windPadding : 0.0f);
		entry.centerRadius = vec4(center, radius > 0.0f && std::isfinite(worldRadius) ? worldRadius : -1.0f);
		if (!AppendFoliagePartInstances(draw.targets, entry) && !invalidFoliageTransformReported)
		{
			ENGINE_LOG_WARN("Foliage instance has an invalid part transform or draw source; its parts were not added.");
			invalidFoliageTransformReported = true;
		}
	}

	for (auto& source : outSources)
	{
		if (!source || source->instances.empty()) continue;
		vec3 low((std::numeric_limits<f32>::max)()), high((std::numeric_limits<f32>::lowest)());
		bool bounded = true;
		for (const auto& entry : source->instances)
		{
			if (entry.centerRadius.w < 0.0f)
			{
				bounded = false;
				break;
			}
			low = glm::min(low, vec3(entry.centerRadius) - vec3(entry.centerRadius.w));
			high = glm::max(high, vec3(entry.centerRadius) + vec3(entry.centerRadius.w));
		}
		if (bounded) source->bounds = BoundingBox(low, high);
	}
	outLoadedPending |= loadedPending;
	return modelsReady && !invalidFoliageTransformReported;
}

bool TerrainSystem::RebuildFoliageDrawSources(TerrainComponent& terrain, const mat4& world, bool forceRebuildAll)
{
	terrain.FoliageDrawWorld = world;
	terrain.FoliageDrawSources.clear();
	const std::size_t cellCount = terrain.FoliageCellActive.size();
	if (cellCount == 0u || terrain.FoliageCellInstances.size() != cellCount)
	{
		bool loadedPending = false;
		const bool ok = BuildFoliageDrawSourcesForInstances(terrain, world, terrain.FoliageInstances, 0u,
			terrain.FoliageInstances.size(), terrain.FoliageDrawSources, loadedPending);
		return loadedPending && ok;
	}
	if (terrain.FoliageCellDrawSources.size() != cellCount || terrain.FoliageCellDrawBuilt.size() != cellCount)
	{
		terrain.FoliageCellDrawSources.assign(cellCount, {});
		terrain.FoliageCellDrawBuilt.assign(cellCount, 0u);
		forceRebuildAll = true;
	}
	if (forceRebuildAll)
		std::fill(terrain.FoliageCellDrawBuilt.begin(), terrain.FoliageCellDrawBuilt.end(), 0u);

	std::size_t totalCellInstances = 0u;
	for (const auto& cell : terrain.FoliageCellInstances)
		totalCellInstances += cell.size();

	bool anyLoadedPending = false;
	bool allReady = true;
	std::size_t pickingOffset = 0u;
	for (std::size_t c = 0u; c < cellCount; ++c)
	{
		const auto& cellInstances = terrain.FoliageCellInstances[c];
		if (terrain.FoliageCellActive[c] != 0u)
		{
			if (terrain.FoliageCellDrawBuilt[c] == 0u)
			{
				const bool cellReady = BuildFoliageDrawSourcesForInstances(terrain, world, cellInstances, pickingOffset,
					totalCellInstances, terrain.FoliageCellDrawSources[c], anyLoadedPending);
				allReady &= cellReady;
				if (cellReady)
					terrain.FoliageCellDrawBuilt[c] = 1u;
			}
			for (const auto& source : terrain.FoliageCellDrawSources[c])
			{
				if (source && !source->instances.empty())
					terrain.FoliageDrawSources.push_back(source);
			}
		}
		pickingOffset += cellInstances.size();
	}
	return anyLoadedPending && allReady;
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
		++terrain.ColorBakeDataVersion;
		terrain.IsDirty = false;
		terrain.HeightDirtyRegion.reset();
	}
}

void TerrainSystem::OnUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	(void)registry;

	for (Scene* scene : activeScenes)
	{
		if (!scene) continue;
		auto& sceneReg = scene->GetRegistry();
		auto view = sceneReg.view<TerrainComponent>();
		for (auto [entity, terrain] : view.each())
		{
			if (!IsComponentEnabled<TerrainComponent>(sceneReg, entity)) continue;
			if (terrain.TileStreamState != ETerrainTileStreamState::Loaded || terrain.IsTileManuallyUnloaded) continue;
			EnsureTerrainResources(terrain);
		}

		// W4: 로컬 2D Shallow Water 유체 시뮬레이션 갱신
		if (scene->IsActive() && !scene->IsPaused() && std::isfinite(dt) && dt > 0.0f)
		{
			RHI* rhi = Renderer::IsCreated() ? Renderer::Get().GetRHI() : nullptr;
			const bool gpuSweHandlesWakes = rhi && rhi->GetCapabilities().SupportsCompute &&
				rhi->GetCapabilities().SupportsBindlessResources &&
				ConsoleRegistry::Get().GetBool("r.Water.ShallowWater2D", true);
			const vec4 sceneWind = ReadSceneWindMotion(FindSceneWind(sceneReg));
			const vec2 shallowWindAccel = vec2(sceneWind.x, sceneWind.y) * (sceneWind.z * sceneWind.w);
			auto fluidView = sceneReg.view<WaterBodyComponent, WorldTransformComponent, FlagComponent>();
			auto terrainWetView = sceneReg.view<TerrainComponent, WorldTransformComponent>();
			for (auto [entity, body, worldTransform, flag] : fluidView.each())
			{
				if (body.BodyType != EWaterBodyType::ShallowWater) continue;
				if (!IsComponentEnabled<WaterBodyComponent>(sceneReg, entity)) continue;
				if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;

				uint64 sig = 14695981039346656037ULL;
				const auto hashCombine = [&sig](uint64 v) { sig ^= v; sig *= 1099511628211ULL; };
				uint32 bits = 0;
				const auto hashFloat = [&](f32 f) { std::memcpy(&bits, &f, sizeof(bits)); hashCombine(bits); };
				hashCombine(body.Subdivisions);
				hashFloat(body.Extent.x); hashFloat(body.Extent.y); hashFloat(body.InitialWaterDepth);
				hashFloat(worldTransform.worldMatrix[3].x); hashFloat(worldTransform.worldMatrix[3].y); hashFloat(worldTransform.worldMatrix[3].z);

				if (!body.FluidSolver || !body.FluidSolver->HasSampledTerrain() || body.CachedSignature != sig)
				{
					if (!body.FluidSolver) body.FluidSolver = std::make_shared<ShallowWaterSolver>();
					body.FluidSolver->Initialize(sceneReg, worldTransform.worldMatrix, body.Extent, body.Subdivisions, body.InitialWaterDepth);
					body.CachedSignature = body.FluidSolver->HasSampledTerrain() ? sig : 0ull;
				}

				if (body.WaterSourceRate > 0.0f)
				{
					const vec3 srcWorld = vec3(worldTransform.worldMatrix * vec4(body.WaterSourceOffset.x, 0.0f, body.WaterSourceOffset.y, 1.0f));
					body.FluidSolver->AddWater(srcWorld.x, srcWorld.z, 4.5f, body.WaterSourceRate * dt * 2.5f);
				}

				// GPU ShallowWater2D가 활성일 때는 동적 항적/착수 파동을 GPU가 단독 처리해 CPU 메쉬 이중 변위를 막는다.
				if (!gpuSweHandlesWakes)
				{
					auto buoyView = sceneReg.view<BuoyancyComponent, RigidBodyComponent, WorldTransformComponent>();
					for (auto [bEnt, buoy, rb, bTransform] : buoyView.each())
					{
						if (!IsComponentEnabled<BuoyancyComponent>(sceneReg, bEnt) || buoy.SubmergedRatio <= 0.0f) continue;
						const vec3 pos = vec3(bTransform.worldMatrix[3]);
						const f32 radius = (std::max)(1.0f, glm::length(vec2(buoy.PontoonHalfExtents.x, buoy.PontoonHalfExtents.z)));
						body.FluidSolver->AddWake(pos.x, pos.z, radius, vec2(rb.LinearVelocity.x, rb.LinearVelocity.z));
					}
				}

				// Phase L5: 폭포/분수(ParticleFluidVolumeComponent) 낙하 지점을 2D 천수 방정식 수량 및 물결(Wake)에 연동
				auto particleFluidView = sceneReg.view<const ParticleFluidVolumeComponent, const WorldTransformComponent>();
				for (auto [pfEnt, pfComp, pfTrans] : particleFluidView.each())
				{
					if (!IsComponentEnabled(sceneReg, pfEnt, pfComp) || pfComp.EmissionRate <= 0.0f) continue;
					const vec3 impactLocal(pfComp.EmitterOffset.x + pfComp.InitialVelocity.x * 0.6f, -pfComp.BoundsHalfExtents.y,
						pfComp.EmitterOffset.z + pfComp.InitialVelocity.z * 0.6f);
					const vec3 impactWorld = vec3(pfTrans.worldMatrix * vec4(impactLocal, 1.0f));
					const f32 splashRadius = (std::max)(1.5f, glm::length(vec2(pfComp.EmitterHalfExtents.x, pfComp.EmitterHalfExtents.z)) * 1.4f);
					const vec3 worldVel = mat3(pfTrans.worldMatrix) * pfComp.InitialVelocity;
					const f32 rateNorm = std::clamp(pfComp.EmissionRate / 4000.0f, 0.1f, 2.5f);
					if (!gpuSweHandlesWakes)
						body.FluidSolver->AddWake(impactWorld.x, impactWorld.z, splashRadius, vec2(worldVel.x, worldVel.z), 0.25f * rateNorm);
					body.FluidSolver->AddWater(impactWorld.x, impactWorld.z, splashRadius * 0.8f, 0.04f * rateNorm * dt);
				}

				body.FluidSolver->Step(dt, 0.992f, shallowWindAccel);

				// 물에 닿은 지형 타일의 RuntimeWaterWetMask를 갱신해 지형이 젖도록 한다(이번 스텝에 젖은 셀은 임시로 2로 표기).
				body.FluidSolver->ForEachWetCell(0.004f, [&](f32 wx, f32 wz)
					{
						for (auto [tEnt, tComp, tTrans] : terrainWetView.each())
						{
							if (tComp.Resolution == 0 || tComp.Width <= 0.0f || tComp.Length <= 0.0f) continue;
							const vec3 local = vec3(glm::inverse(tTrans.worldMatrix) * vec4(wx, 0.0f, wz, 1.0f));
							const f32 u = (local.x + tComp.Width * 0.5f) / tComp.Width;
							const f32 v = (local.z + tComp.Length * 0.5f) / tComp.Length;
							if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) continue;

							const uint32 axisCount = tComp.Resolution + 1u;
							const std::size_t sampleCount = static_cast<std::size_t>(axisCount) * axisCount;
							if (tComp.RuntimeWaterWetMask.size() != sampleCount)
								tComp.RuntimeWaterWetMask.assign(sampleCount, 0u);

							const uint32 px = (std::min)(static_cast<uint32>(std::lround(u * static_cast<f32>(tComp.Resolution))), tComp.Resolution);
							const uint32 pz = (std::min)(static_cast<uint32>(std::lround(v * static_cast<f32>(tComp.Resolution))), tComp.Resolution);
							const std::size_t wIdx = static_cast<std::size_t>(pz) * axisCount + px;
							uint8& cell = tComp.RuntimeWaterWetMask[wIdx];
							if (cell == 0u)
								tComp.MarkAttributeDirty(PixelRect{ px, pz, px + 1u, pz + 1u });
							cell = 2u;
							break;
						}
					});
			}

			// 이번 스텝에 물이 닿지 않은 기존 젖음 셀(1)을 건조(0)로 되돌리고 젖은 셀(2)을 확정(1)한다.
			for (auto [tEnt, tComp, tTrans] : terrainWetView.each())
			{
				if (tComp.RuntimeWaterWetMask.empty() || tComp.Resolution == 0) continue;
				const uint32 axisCount = tComp.Resolution + 1u;
				const std::size_t sampleCount = static_cast<std::size_t>(axisCount) * axisCount;
				if (tComp.RuntimeWaterWetMask.size() != sampleCount)
				{
					tComp.RuntimeWaterWetMask.clear();
					continue;
				}

				uint32 minX = axisCount, minZ = axisCount, maxX = 0, maxZ = 0;
				for (uint32 pz = 0; pz < axisCount; ++pz)
				{
					const std::size_t row = static_cast<std::size_t>(pz) * axisCount;
					for (uint32 px = 0; px < axisCount; ++px)
					{
						uint8& cell = tComp.RuntimeWaterWetMask[row + px];
						if (cell == 2u)
						{
							cell = 1u;
						}
						else if (cell == 1u)
						{
							cell = 0u;
							minX = (std::min)(minX, px);
							minZ = (std::min)(minZ, pz);
							maxX = (std::max)(maxX, px + 1u);
							maxZ = (std::max)(maxZ, pz + 1u);
						}
					}
				}
				if (minX < maxX && minZ < maxZ)
					tComp.MarkAttributeDirty(PixelRect{ minX, minZ, maxX, maxZ });
			}
		}
	}
}

void TerrainSystem::OnLateUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	(void)registry;
	(void)dt;
	// shortcut: TransformSystem의 LateUpdate가 먼저 돌아 타일 Transform 교정은 다음 프레임 월드 행렬에 반영된다.
	// 기즈모·인스펙터가 타일 Transform 편집을 막으므로 교정은 드물다. 1프레임 지연이 문제되면 TransformSystem 앞으로 옮긴다.
	for (Scene* scene : activeScenes)
		if (scene) TerrainUtility::SyncLandscapeTiles(scene->GetRegistry());
}

void TerrainSystem::OnSubmit(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	(void)registry;

	m_LastFrameStats = {};

	const auto submitStart = std::chrono::steady_clock::now();
	auto& renderer = Renderer::Get();
	struct SubmitTimer
	{
		RHI* Device;
		std::chrono::steady_clock::time_point Start;
		std::chrono::steady_clock::duration FoliagePrepare{};
		std::chrono::steady_clock::duration FoliagePassSubmit{};

		~SubmitTimer()
		{
			if (!Device) return;
			const auto elapsed = std::chrono::steady_clock::now() - Start;
			using Milliseconds = std::chrono::duration<f32, std::milli>;
			Device->RecordTerrainSubmitCPUMs(Milliseconds(elapsed).count(), Milliseconds(FoliagePrepare).count(),
				Milliseconds(FoliagePassSubmit).count());
		}
	} submitTimer{ renderer.GetRHI(), submitStart };

	struct TargetPassEntry
	{
		RenderPass* pass = nullptr;
		CameraBuffer camera{};
		bool hasCamera = false;
		CameraBuffer lodCamera{};
		bool hasLODCamera = false;
		bool isShadow = false;
		bool acceptsFoliage = true;
		std::optional<BoundingBox> pointShadowBounds;
		RHIFoliagePassMetric foliageMetric{};
	};
	vector<TargetPassEntry> targetPasses;
	std::optional<ShadowLightSet> shadowLights;

	for (const auto& viewport : renderer.GetActiveViewportCameras())
	{
		RenderPass* pass = viewport.renderPass;
		if (!pass || !viewport.acceptsSceneSubmissions) continue;

		const ERenderPassType passType = pass->GetPassType();
		const bool isShadowPass = passType == ERenderPassType::Shadow;
		if (!isShadowPass && !viewport.hasCamera) continue;

		if (passType != ERenderPassType::Geometry && passType != ERenderPassType::Forward &&
			passType != ERenderPassType::ForwardTransparent && !isShadowPass)
			continue;

		const auto exists = std::find_if(targetPasses.begin(), targetPasses.end(),
			[pass](const TargetPassEntry& entry) { return entry.pass == pass; });
		if (exists == targetPasses.end())
		{
			bool acceptsFoliage = true;
			std::optional<BoundingBox> pointShadowBounds;
			if (isShadowPass)
			{
				// Render updates the light buffer after terrain submission, so select from the current scenes.
				if (!shadowLights)
					shadowLights = LightManager::CollectShadowLights(activeScenes);

				const auto& depthName = pass->GetDepthStencilName();
				const auto* depthTarget = depthName.empty() ? nullptr : RenderTargetManager::Get().GetRenderTarget(depthName);
				const auto* depthTexture = depthTarget ? depthTarget->GetTexture() : nullptr;
				const bool isPointShadow = depthTexture && depthTexture->GetDimension() == ETextureDimension::TextureCube;
				const bool hasShadowLight = isPointShadow
					? shadowLights->PointLight != INVALID_SHADOW_LIGHT
					: (shadowLights->CascadeLight != INVALID_SHADOW_LIGHT || shadowLights->SpotLight != INVALID_SHADOW_LIGHT);
				acceptsFoliage = pass->IsEnabled() && hasShadowLight;
				if (acceptsFoliage && isPointShadow)
				{
					// Use the bounds of all six cube faces, including their corners.
					const vec3 center(shadowLights->PointShadowPosRange);
					const vec3 halfExtent(shadowLights->PointShadowPosRange.w);
					const BoundingBox bounds(center - halfExtent, center + halfExtent);
					if (bounds.IsValid()) pointShadowBounds = bounds;
				}
			}
			targetPasses.push_back({ pass, viewport.cameraBuffer, viewport.hasCamera,
				viewport.lodCamera, viewport.hasLODCamera, isShadowPass, acceptsFoliage, pointShadowBounds });
		}
	}

	if (targetPasses.empty()) return;

	// 식생 셀 생성 기준: 그림자가 아닌 카메라 뷰의 LOD 카메라(없으면 카메라) 위치.
	std::vector<vec3> foliageEyes;
	for (const auto& target : targetPasses)
		if (!target.isShadow && target.hasCamera)
			foliageEyes.push_back(target.hasLODCamera ? target.lodCamera.cameraPosition : target.camera.cameraPosition);

	struct PreparedTile
	{
		entt::entity entity;
		TerrainComponent& terrain;
		const WorldTransformComponent& worldTransform;
		MaterialInterface* material;
		BoundingBox worldBounds;
		vec2 cellSpacing;
		f32 minTileDistance;
		bool hasTileBounds;
		bool anyTileRefCamera;
	};
	// Must match the texture slots and edge bits in terrainVS.hlsl.
	constexpr std::array<std::pair<int32, int32>, 4> neighborOffsets{ { {-1, 0}, {1, 0}, {0, -1}, {0, 1} } };
	using TileCoord = std::pair<int64, int64>;

	for (Scene* scene : activeScenes)
	{
		if (!scene) continue;

		const uint32 sceneHash = static_cast<uint32>(std::hash<const Scene*>{}(scene)) | 1u;
		std::vector<PreparedTile> preparedTiles;
		std::multimap<TileCoord, std::size_t> tilesByCoord;
		auto view = scene->GetRegistry().view<TerrainComponent, WorldTransformComponent, FlagComponent>();
		for (auto [entity, terrain, worldTransform, flag] : view.each())
		{
			if (!IsComponentEnabled<TerrainComponent>(scene->GetRegistry(), entity)) continue;
			if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;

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
					terrain.FoliageDrawSources.clear();
					terrain.FoliageCellDrawSources.clear();
					terrain.FoliageCellDrawBuilt.clear();
					terrain.IsFoliageDirty = true;
					terrain.IsUsingProxyLod = false;
					terrain.ProxyMesh.reset();
					if (terrain.RaytracedMesh)
					{
						if (Renderer::IsCreated())
							Renderer::Get().FlushRenderThread();
						if (RaytracingSceneManager::IsCreated())
							RaytracingSceneManager::Get().InvalidateBottomLevel(*terrain.RaytracedMesh);
						terrain.RaytracedMesh.reset();
					}
					terrain.RaytracedMeshSignature = 0;
					terrain.RaytracedMeshPendingSignature = 0;
					terrain.RaytracedMeshBakedColorGen = 0;
					terrain.RaytracedMeshRebuildDelay = 0.0f;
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

			tilesByCoord.emplace(TileCoord{ terrain.TileX, terrain.TileZ }, preparedTiles.size());
			preparedTiles.push_back({ entity, terrain, worldTransform, material, tileWorldBounds, cellSpacing,
				minTileDistance, hasTileBounds, anyTileRefCamera });
		}

		// All resident tiles now have their current heightmaps, independent of ECS iteration order.
		for (const auto& [entity, terrain, worldTransform, material, tileWorldBounds, cellSpacing,
			minTileDistance, hasTileBounds, anyTileRefCamera] : preparedTiles)
		{
			const uint32 entityId = static_cast<uint32>(entt::to_integral(entity));
			const uint64 axisCount = static_cast<uint64>(terrain.Resolution) + 1;
			const uint64 baseMotionStamp = MakeHeightfieldMotionStamp(terrain.HeightmapTexture.get(), terrain.MaxHeight, cellSpacing.x, cellSpacing.y);
			const uint32 pickingId = PickingManager::RegisterPickingEntityIfActive<TerrainComponent>(scene, entity);

			HeightfieldDrawData baseHeightfield{};
			baseHeightfield.heightmap = terrain.HeightmapTexture;
			baseHeightfield.splatmap = terrain.SplatmapTexture;
			baseHeightfield.splatmapExtra = terrain.SplatmapExtraTexture;
			baseHeightfield.holeMask = terrain.HoleMaskTexture;
			FillTerrainLayerDrawData(terrain, baseHeightfield);
			baseHeightfield.maxHeight = terrain.MaxHeight;
			baseHeightfield.cellSpacing = cellSpacing;
			RequestTerrainColorBake(terrain, baseHeightfield, worldTransform.worldMatrix);

			// DXR 반사·ProbeGI TLAS용 지형 베이킹 메시 유지(높이·ColorBake 갱신 시에만 Submit 스레드에서 재빌드).
			const auto* rhiForRt = Renderer::IsCreated() ? Renderer::Get().GetRHI() : nullptr;
			const bool wantTerrainRt = rhiForRt &&
				rhiForRt->GetCapabilities().SupportsInlineRaytracing &&
				rhiForRt->GetCapabilities().SupportsBindlessResources &&
				RaytracingSceneManager::IsCreated() &&
				RaytracingSceneManager::Get().IsSupported() &&
				ConsoleRegistry::Get().GetBool("r.Raytracing.TerrainReflections", true);
			if (wantTerrainRt)
			{
				const auto computeRtSig = [&](uint64& outBakeGen) -> uint64
				{
					uint64 sig = 14695981039346656037ull;
					const auto mixRt = [&](const void* ptr, std::size_t bytes)
					{
						const auto* p = static_cast<const uint8*>(ptr);
						for (std::size_t i = 0; i < bytes; ++i)
						{
							sig ^= p[i];
							sig *= 1099511628211ull;
						}
					};
					mixRt(&terrain.Resolution, sizeof(terrain.Resolution));
					mixRt(&terrain.Width, sizeof(terrain.Width));
					mixRt(&terrain.Length, sizeof(terrain.Length));
					mixRt(&terrain.MaxHeight, sizeof(terrain.MaxHeight));
					mixRt(&terrain.ColorBakeDataVersion, sizeof(terrain.ColorBakeDataVersion));
					outBakeGen = terrain.ColorBake ? terrain.ColorBake->generation.load(std::memory_order_acquire) : 0ull;
					mixRt(&outBakeGen, sizeof(outBakeGen));
					return sig == 0ull ? 1ull : sig;
				};

				uint64 bakeGen = 0ull;
				const uint64 rtSig = computeRtSig(bakeGen);
				if (terrain.RaytracedMeshSignature != rtSig)
				{
					if (terrain.RaytracedMeshPendingSignature != rtSig)
					{
						terrain.RaytracedMeshPendingSignature = rtSig;
						// 최초 생성 및 첫 ColorBake 완료는 즉시 반영하고, 연속 편집 중에는 0.25s 디바운스로 스톨·BLAS 급증을 막는다.
						const bool immediate = (terrain.RaytracedMeshSignature == 0ull) ||
							(terrain.RaytracedMeshBakedColorGen == 0ull && bakeGen > 0ull);
						terrain.RaytracedMeshRebuildDelay = immediate ? 0.0f : 0.25f;
					}
					else if (terrain.RaytracedMeshRebuildDelay > 0.0f)
					{
						const f32 stepDt = (std::isfinite(dt) && dt > 0.0f) ? (std::min)(dt, 0.1f) : (1.0f / 60.0f);
						terrain.RaytracedMeshRebuildDelay = (std::max)(0.0f, terrain.RaytracedMeshRebuildDelay - stepDt);
					}

					if (terrain.RaytracedMeshRebuildDelay <= 0.0f)
					{
						// 최초 생성 포함 RHI 버퍼 업로드·ColorBake 픽셀 읽기 전 RenderThread 완료를 보장한다.
						if (Renderer::IsCreated())
							Renderer::Get().FlushRenderThread();
						uint64 flushedBakeGen = 0ull;
						const uint64 flushedSig = computeRtSig(flushedBakeGen);
						if (terrain.RaytracedMesh && RaytracingSceneManager::IsCreated())
							RaytracingSceneManager::Get().InvalidateBottomLevel(*terrain.RaytracedMesh);
						if (Mesh* builtRtMesh = TerrainUtility::CreateRaytracedTerrainMesh(terrain, 128u))
							terrain.RaytracedMesh = WrapOwnedMesh(builtRtMesh);
						else
							terrain.RaytracedMesh.reset();
						terrain.RaytracedMeshSignature = flushedSig;
						terrain.RaytracedMeshPendingSignature = flushedSig;
						terrain.RaytracedMeshBakedColorGen = flushedBakeGen;
						terrain.RaytracedMeshRebuildDelay = 0.0f;
					}
				}
			}
			else if (terrain.RaytracedMesh || terrain.RaytracedMeshSignature != 0ull)
			{
				if (terrain.RaytracedMesh)
				{
					if (Renderer::IsCreated())
						Renderer::Get().FlushRenderThread();
					if (RaytracingSceneManager::IsCreated())
						RaytracingSceneManager::Get().InvalidateBottomLevel(*terrain.RaytracedMesh);
					terrain.RaytracedMesh.reset();
				}
				terrain.RaytracedMeshSignature = 0;
				terrain.RaytracedMeshPendingSignature = 0;
				terrain.RaytracedMeshBakedColorGen = 0;
				terrain.RaytracedMeshRebuildDelay = 0.0f;
			}

			std::shared_ptr<HeightfieldNormalNeighbors> normalNeighbors;
			const entt::entity landscape = TerrainUtility::FindOwningLandscape(scene->GetRegistry(), entity);
			for (std::size_t edge = 0; edge < neighborOffsets.size(); ++edge)
			{
				const auto [dx, dz] = neighborOffsets[edge];
				const TileCoord coord{ static_cast<int64>(terrain.TileX) + dx, static_cast<int64>(terrain.TileZ) + dz };
				const auto [first, last] = tilesByCoord.equal_range(coord);
				for (auto it = first; it != last; ++it)
				{
					const auto& neighbor = preparedTiles[it->second];
					// 다른 랜드스케이프의 타일과는 노멀을 공유하지 않는다(R1-4).
					if (TerrainUtility::FindOwningLandscape(scene->GetRegistry(), neighbor.entity) != landscape) continue;
					if (!TerrainUtility::CanShareTerrainNormalEdge(terrain, neighbor.terrain,
						worldTransform.worldMatrix, neighbor.worldTransform.worldMatrix, dx, dz))
						continue;

					if (!normalNeighbors) normalNeighbors = std::make_shared<HeightfieldNormalNeighbors>();
					(*normalNeighbors)[edge] = neighbor.terrain.HeightmapTexture;
					break;
				}
			}
			baseHeightfield.normalNeighbors = std::move(normalNeighbors);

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
					if (terrain.IsUsingProxyLod) return;
					if (terrain.FoliageLayers.empty())
					{
						terrain.FoliageDrawSources.clear();
						terrain.FoliageCellDrawSources.clear();
						terrain.FoliageCellDrawBuilt.clear();
						return;
					}
					const auto prepareStart = std::chrono::steady_clock::now();
					const uint64 cfgHash = TerrainUtility::ComputeFoliageConfigHash(terrain);
					ResourceHandle<Mesh> billboardMesh;
					for (const auto& rule : terrain.FoliageLayers)
					{
						if (!rule.Enabled) continue;
						const auto layer = GetFoliageAppearance(rule);
						if (!layer.ModelHandle.GetRawHandle().IsValid()) continue;

						const bool hasBillboard = layer.ModelVariants.empty() ? layer.BillboardMaterialHandle.GetRawHandle().IsValid() :
							std::any_of(layer.ModelVariants.begin(), layer.ModelVariants.end(), [](const auto& variant)
								{ return !variant.UseAuthoredLod2 && variant.BillboardMaterialHandle.GetRawHandle().IsValid(); });
						if (hasBillboard)
						{
							billboardMesh = ResourceManager::Get().GetResourceHandle<Mesh>(L"QuadMesh");
							break;
						}
					}
					const uint64 modelStateHash = TerrainUtility::ComputeFoliageModelStateHash(terrain, billboardMesh);
					const bool reset = terrain.IsFoliageDirty || terrain.FoliageConfigHash != cfgHash;
					const bool regenerate = UpdateFoliageCells(terrain, worldTransform.worldMatrix, foliageEyes, reset);
					if (regenerate)
					{
						terrain.FoliageGeneration = NextFoliageGeneration();
						terrain.FoliageConfigHash = cfgHash;
						terrain.IsFoliageDirty = false;
					}
					const bool fullRebuild = reset || terrain.FoliageModelStateHash != modelStateHash || terrain.FoliageDrawWorld != worldTransform.worldMatrix;
					if (regenerate || fullRebuild)
					{
						const bool refreshModelHash = RebuildFoliageDrawSources(terrain, worldTransform.worldMatrix, fullRebuild);
						terrain.FoliageModelStateHash = refreshModelHash
							? TerrainUtility::ComputeFoliageModelStateHash(terrain, billboardMesh) : modelStateHash;
					}

					const auto passSubmitStart = std::chrono::steady_clock::now();
					submitTimer.FoliagePrepare += passSubmitStart - prepareStart;
					{
						std::vector<StaticDrawCommand> cpuCommands;
						uint32 foliagePickingBase = 0u;
						uint32 foliagePickingCount = 0u;
						const bool hasIndividualPicking = std::any_of(terrain.FoliageDrawSources.begin(), terrain.FoliageDrawSources.end(),
							[](const auto& source) { return source && source->individualPicking && !source->instances.empty(); });
						if (pickingId != 0u && hasIndividualPicking)
						{
							if (terrain.FoliageInstances.size() <= 0x00ffffffu)
							{
								const uint32 count = static_cast<uint32>(terrain.FoliageInstances.size());
								foliagePickingBase = PickingManager::RegisterPickingSubobjectsIfActive(scene, entity,
									entt::type_hash<TerrainComponent>::value(), count, terrain.FoliageGeneration);
								if (foliagePickingBase != 0u) foliagePickingCount = count;
							}
							if (foliagePickingBase == 0u)
								ENGINE_LOG_WARN("Foliage picking IDs are unavailable for terrain {}; using the tile ID.", entityId);
						}
						auto* streamer = ResourceStreamer::IsCreated() && ResourceStreamer::Get().HasEntries()
							? &ResourceStreamer::Get() : nullptr;
						for (const auto& source : terrain.FoliageDrawSources)
						{
							if (!source || source->instances.empty()) continue;
							if (streamer && source->materialOwners[0].IsValid())
								streamer->RequestMaterial(*source->materials[0], 0.0f, 1.0f);
							const FoliageDrawBatch batch{ source, { sceneHash, entityId, 0u }, pickingId, terrain.EnableGpuFoliage,
								source->individualPicking ? foliagePickingBase : 0u, source->individualPicking ? foliagePickingCount : 0u };
							for (TargetPassEntry& target : targetPasses)
							{
								if (!target.acceptsFoliage || !target.pass->IsAcceptsBlendMode(source->materials[0]->GetBlendMode())) continue;
								if (target.isShadow && !source->castShadows) continue; // 그림자 CPU 배치 수에서도 빠지게 여기서 거른다.
								if (target.pointShadowBounds && source->bounds && source->bounds->IsValid() &&
									!Collision::Intersects(*target.pointShadowBounds, *source->bounds))
									continue;
								// 64m 셀 바운드가 패스 유효 거리(특히 Shadow의 shadowRange) 밖이면 제출 자체를 생략한다.
								if (source->bounds && source->bounds->IsValid() && (target.hasLODCamera || target.hasCamera))
								{
									const vec3 refEye = target.hasLODCamera ? target.lodCamera.cameraPosition : target.camera.cameraPosition;
									const vec2 activeRange = (target.isShadow && source->shadowRange && source->shadowRange->x > 0.0f)
										? *source->shadowRange : source->range;
									if (activeRange.x > 0.0f)
									{
										const vec3 closest = glm::clamp(refEye, source->bounds->min, source->bounds->max);
										const vec3 delta = closest - refEye;
										if (glm::dot(delta, delta) > activeRange.x * activeRange.x)
											continue;
									}
								}
								const bool geometry = target.pass->GetPassType() == ERenderPassType::Geometry;
								const bool acceptsLastLod = target.pass->IsAcceptsBlendMode(source->materials[source->lodCount - 1u]->GetBlendMode());
								const bool allowGpuPass = (geometry && acceptsLastLod) || target.isShadow;
								if (allowGpuPass &&
									(batch.allowGpu || renderer.IsGpuDrivenGeometryEnabled()))
								{
									FoliageDrawBatch viewBatch = batch;

									if (target.hasLODCamera)
										viewBatch.lodEye = target.lodCamera.cameraPosition;
									else if (target.hasCamera)
										viewBatch.lodEye = target.camera.cameraPosition;

									renderer.SubmitFoliage(viewBatch, target.pass->GetID());

									++target.foliageMetric.GpuBatches;
									continue;
								}
								const vec3* eye = target.hasLODCamera ? &target.lodCamera.cameraPosition
									: (target.hasCamera ? &target.camera.cameraPosition : nullptr);
								const auto buildStart = std::chrono::steady_clock::now();
								cpuCommands.clear();
								std::optional<Frustum> foliageFrustum;

								if (geometry && target.hasCamera)
									foliageFrustum = FrustumCuller::ExtractFrustum(target.camera.viewProjMatrix);

								AppendFoliageCpuDraws(
									batch, eye, !geometry || !acceptsLastLod, cpuCommands,
									target.isShadow, foliageFrustum ? &*foliageFrustum : nullptr);

								const auto queueStart = std::chrono::steady_clock::now();
								for (const auto& command : cpuCommands)
									renderer.SubmitStatic(command, target.pass->GetID());

								const auto queueEnd = std::chrono::steady_clock::now();
								using Milliseconds = std::chrono::duration<f32, std::milli>;
								auto& metric = target.foliageMetric;
								++metric.CpuBatches;
								metric.CpuCommands += static_cast<uint64>(cpuCommands.size());
								metric.CpuBuildMs += Milliseconds(queueStart - buildStart).count();
								metric.CpuQueueMs += Milliseconds(queueEnd - queueStart).count();
							}
						}
					}
					submitTimer.FoliagePassSubmit += std::chrono::steady_clock::now() - passSubmitStart;
				};

			const auto submitWaterMesh = [&](Mesh* waterMesh, uint32 subId)
				{
					if (!waterMesh) return;
					MaterialInterface* waterMat = terrain.WaterMaterial.Get() ? terrain.WaterMaterial.Get() : GetDefaultTerrainWaterMaterial();
					if (!waterMat) return;
					StaticDrawCommand waterCmd;
					waterCmd.mesh = waterMesh;
					waterCmd.material = waterMat;
					// 새 물 경로(waterSurface 계열)면 칠한 물은 파도 없이 평면이다(CustomData.z = 1, R6a 수체와 같은 약속).
					if (waterMat->HasParameter("Absorption"))
						waterCmd.customData.z = 1.0f;
					waterCmd.worldMatrix = worldTransform.worldMatrix;
					waterCmd.objectId = { sceneHash, entityId, subId };
					waterCmd.pickingId = pickingId;
					BoundingBox waterLocal(waterMesh->GetMin(), waterMesh->GetMax());
					BoundingBox waterWorld{};
					if (TerrainUtility::ComputeChunkWorldBounds(waterLocal, worldTransform.worldMatrix, waterWorld))
						waterCmd.worldBounds = waterWorld;
					for (const TargetPassEntry& target : targetPasses)
					{
						if (target.isShadow || !target.pass->IsAcceptsBlendMode(waterMat->GetBlendMode())) continue;
						renderer.SubmitStatic(waterCmd, target.pass->GetID());
					}
				};

			if (terrain.IsWaterDirty)
			{
				if (terrain.WaterHeightData.size() == axisCount * axisCount)
				{
					if (terrain.EnableChunkLOD && terrain.ChunkCountPerAxis > 1 && terrain.Resolution > 1 && !terrain.Chunks.empty())
					{
						for (auto& chunk : terrain.Chunks)
							chunk.WaterMesh = WrapOwnedMesh(TerrainUtility::CreateWaterMesh(terrain, chunk.MinVertexX, chunk.MaxVertexX, chunk.MinVertexZ, chunk.MaxVertexZ));
						terrain.SingleWaterMesh.reset();
					}
					else
					{
						terrain.SingleWaterMesh = WrapOwnedMesh(TerrainUtility::CreateWaterMesh(terrain, 0u, terrain.Resolution, 0u, terrain.Resolution));
					}
				}
				else
				{
					for (auto& chunk : terrain.Chunks) chunk.WaterMesh.reset();
					terrain.SingleWaterMesh.reset();
				}
				terrain.IsWaterDirty = false;
			}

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

				for (std::size_t chunkIndex = 0; chunkIndex < terrain.Chunks.size(); ++chunkIndex)
				{
					if (!chunkBoundsValid[chunkIndex] || !terrain.Chunks[chunkIndex].IsLoaded || !terrain.Chunks[chunkIndex].WaterMesh) continue;
					submitWaterMesh(terrain.Chunks[chunkIndex].WaterMesh.get(), static_cast<uint32>(0x8000u + chunkIndex));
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
			if (terrain.SingleWaterMesh)
				submitWaterMesh(terrain.SingleWaterMesh.get(), 0x8000u);
			submitTerrainFoliage();
		}

		// W3: WaterBodyComponent (River 스플라인 / Lake / Ocean) 자동 메시 빌드 및 제출
		auto waterBodyView = scene->GetRegistry().view<WaterBodyComponent, WorldTransformComponent, FlagComponent>();
		for (auto [entity, body, worldTransform, flag] : waterBodyView.each())
		{
			if (!IsComponentEnabled<WaterBodyComponent>(scene->GetRegistry(), entity)) continue;
			if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;

			uint64 sig = 14695981039346656037ULL;
			const auto hashCombine = [&sig](uint64 v) { sig ^= v; sig *= 1099511628211ULL; };
			hashCombine(static_cast<uint64>(body.BodyType));
			hashCombine(static_cast<uint64>(body.Subdivisions));
			uint32 bits = 0;
			const auto hashFloat = [&](f32 f) { std::memcpy(&bits, &f, sizeof(bits)); hashCombine(bits); };

			MaterialInterface* waterMat = body.WaterMaterial.Get() ? body.WaterMaterial.Get() : GetDefaultTerrainWaterMaterial();
			if (!waterMat) continue;
			const bool newWaterPath = waterMat->HasParameter("Absorption");
			// 새 물 경로(waterSurface 계열) 머티리얼이면 파도 여부를 VS 종류가 아니라 BodyType으로 정한다(CustomData.z: 1 평면, 2 파도).
			// 부력·WaterQuery와 같은 기준이라 화면 수면과 떠 있는 물체가 어긋나지 않는다.
			const bool surfaceWaves = body.BodyType == EWaterBodyType::Ocean && body.UseOceanWaves;
			// 지형 높이가 바뀌었는지 보는 서명(옆면 바닥·정점 수심이 지형을 따른다).
			const auto terrainSignature = [&]() -> uint64
				{
					uint64 terrainSig = 14695981039346656037ULL;
					const auto mix = [&terrainSig](uint64 v) { terrainSig ^= v; terrainSig *= 1099511628211ULL; };
					const auto mixFloat = [&](f32 f) { uint32 b = 0; std::memcpy(&b, &f, sizeof(b)); mix(b); };
					auto terrainView = scene->GetRegistry().view<TerrainComponent, WorldTransformComponent>();
					for (auto [terrainEntity, terrain, terrainTransform] : terrainView.each())
					{
						mix(static_cast<uint64>(entt::to_integral(terrainEntity)));
						mix(terrain.ColorBakeDataVersion);
						mix(static_cast<uint64>(terrain.TileStreamState));
						mix(terrain.HeightData.size());
						mixFloat(terrainTransform.worldMatrix[3].x); mixFloat(terrainTransform.worldMatrix[3].y); mixFloat(terrainTransform.worldMatrix[3].z);
					}
					return terrainSig;
				};
			// 월드 점 바로 아래 지형까지의 정지 수심(m). 지형이 없으면 noGroundDepth(깊은 물, 파도 그대로).
			constexpr f32 noGroundDepth = 1.0e4f;
			const auto restDepthAt = [&](const vec3& world) -> f32
				{
					TerrainSurfaceSample ground{};
					return TerrainUtility::SampleSceneHeightWorld(scene->GetRegistry(), world.x, world.z, ground) ? world.y - ground.WorldY : noGroundDepth;
				};

			if (body.BodyType == EWaterBodyType::ShallowWater)
			{
				if (!body.FluidSolver)
				{
					body.FluidSolver = std::make_shared<ShallowWaterSolver>();
					body.FluidSolver->Initialize(scene->GetRegistry(), worldTransform.worldMatrix, body.Extent, body.Subdivisions, body.InitialWaterDepth);
				}
				body.CachedMesh = body.FluidSolver->BuildMesh();
			}
			else if (body.BodyType == EWaterBodyType::River)
			{
				const auto* spline = scene->GetRegistry().try_get<SplineComponent>(entity);
				if (!spline || !spline->IsValid()) continue;
				hashFloat(body.RiverWidth);
				hashFloat(body.FlowSpeed);
				hashCombine(body.ConformToTerrain ? 1u : 0u);
				hashFloat(body.TerrainSurfaceOffset);
				hashFloat(body.SlopeFlowBoost);
				hashCombine(spline->Closed ? 1u : 0u);
				hashCombine(spline->Points.size());
				for (const auto& pt : spline->Points)
				{
					hashFloat(pt.Position.x); hashFloat(pt.Position.y); hashFloat(pt.Position.z);
				}
				if (body.ConformToTerrain)
				{
					for (int col = 0; col < 4; ++col)
						for (int row = 0; row < 4; ++row) hashFloat(worldTransform.worldMatrix[col][row]);
					hashCombine(terrainSignature());
				}
				if (!body.CachedMesh || body.CachedSignature != sig)
				{
					body.CachedMesh = WrapOwnedMesh(TerrainUtility::CreateRiverSplineMesh(
						*spline, worldTransform.worldMatrix, body.RiverWidth, body.FlowSpeed, body.Subdivisions,
						&body.CachedSkirtOutlines, &scene->GetRegistry(),
						body.ConformToTerrain, body.TerrainSurfaceOffset, body.SlopeFlowBoost));
					body.CachedSignature = sig;
				}
			}
			else
			{
				hashFloat(body.Extent.x);
				hashFloat(body.Extent.y);
				// 새 물 경로의 파도 바다는 정점 색 A에 정지 수심을 굽는다(R6c-3 수심 감쇠). 변환·지형이 바뀌면 다시 만든다.
				// shortcut: 수심은 격자 정점에서만 샘플링해 보간한다(최대 128칸), 넓은 바다의 해안선이 거칠게 감쇠되면 해안 쪽 격자를 촘촘히 한다.
				const bool bakeDepth = newWaterPath && surfaceWaves;
				hashCombine(bakeDepth ? 1u : 0u);
				const f32 width = (std::max)(1.0f, body.Extent.x);
				const f32 length = (std::max)(1.0f, body.Extent.y);
				const f32 minClipmapExtent = std::clamp(ConsoleRegistry::Get().GetFloat("r.Water.OceanClipmapMinExtent", 160.0f), 16.0f, 4096.0f);
				const bool useOceanClipmap = surfaceWaves && body.VolumeDepth <= 0.0f &&
					(std::max)(width, length) >= minClipmapExtent &&
					ConsoleRegistry::Get().GetBool("r.Water.OceanClipmap", true);
				const bool lakeClipmapEnabled = ConsoleRegistry::Get().GetBool("r.Water.LakeClipmap", true);
				const f32 lakeMinSpacing = std::clamp(ConsoleRegistry::Get().GetFloat("r.Water.LakeClipmapMinSpacing", 0.20f), 0.05f, 1.0f);
				// Feature (1): 소·중형 호수 및 근거리 수면(160m 미만 Ocean 포함)에도 AABB 클리핑 로컬 고밀도 클립맵을 적용한다.
				const bool useLakeClipmap = !useOceanClipmap && lakeClipmapEnabled &&
					(body.BodyType == EWaterBodyType::Lake || body.BodyType == EWaterBodyType::Ocean) &&
					(std::max)(width, length) > lakeMinSpacing * 16.0f;
				const bool useClipmap = useOceanClipmap || useLakeClipmap;
				hashCombine(useOceanClipmap ? 1u : 0u);
				hashCombine(useLakeClipmap ? 1u : 0u);
				if (bakeDepth)
				{
					for (int col = 0; col < 4; ++col)
						for (int row = 0; row < 4; ++row) hashFloat(worldTransform.worldMatrix[col][row]);
					hashCombine(terrainSignature());
				}
				if (useClipmap)
				{
					OceanClipmapConfig clipCfg{};
					if (useOceanClipmap)
					{
						clipCfg.Extent = vec2(width, length);
						clipCfg.RingResolution = std::clamp((body.Subdivisions / 4u) * 4u, 32u, 64u);
						clipCfg.BaseCellSize = 0.40f;
						clipCfg.RingCount = 0u;
						clipCfg.BakeDepth = bakeDepth;
						clipCfg = OceanClipmapMesh::SanitizeConfig(clipCfg);
					}
					else
					{
						const uint32 lakeRingRes = std::clamp((body.Subdivisions / 4u) * 4u, 24u, 48u);
						clipCfg = OceanClipmapMesh::MakeLakeConfig(vec2(width, length), lakeMinSpacing, lakeRingRes, bakeDepth);
					}

					const f32 detWorld = glm::determinant(worldTransform.worldMatrix);
					const bool hasValidInv = std::isfinite(detWorld) && std::abs(detWorld) > 1.0e-6f;
					const mat4 invWorld = hasValidInv ? glm::inverse(worldTransform.worldMatrix) : mat4(1.0f);
					vec2 camLocalXZ(0.0f);
					if (!foliageEyes.empty() && hasValidInv)
					{
						const vec3 camLocal = vec3(invWorld * vec4(foliageEyes.front(), 1.0f));
						camLocalXZ = vec2(camLocal.x, camLocal.z);
					}

					// 카메라가 호수 밖 원거리에서 바라볼 때 활성 폭포 낙수점이 호수 위에 떨어지면 Ring 0을 낙수 지점에 집중한다.
					const bool camOutsideLake = foliageEyes.empty() ||
						std::abs(camLocalXZ.x) > width * 0.5f + 8.0f ||
						std::abs(camLocalXZ.y) > length * 0.5f + 8.0f;
					if (useLakeClipmap && hasValidInv && camOutsideLake)
					{
						const f32 waterWorldY = worldTransform.worldMatrix[3].y;
						auto fluidVolView = scene->GetRegistry().view<const ParticleFluidVolumeComponent, const WorldTransformComponent>();
						for (auto [fluidEntity, fluidVol, fluidXf] : fluidVolView.each())
						{
							if (!IsComponentEnabled(scene->GetRegistry(), fluidEntity, fluidVol))
								continue;
							if (fluidVol.CohesiveBlobMode || fluidVol.EmissionRate <= 0.0f)
								continue;
							if (const auto* fluidFlag = scene->GetRegistry().try_get<const FlagComponent>(fluidEntity);
								fluidFlag && (!fluidFlag->IsActiveInHierarchy() || !fluidFlag->IsVisibleInHierarchy() || HasFlag(fluidFlag->effectiveFlags, EEntityFlag::Dead)))
								continue;

							const vec3 srcWorld = vec3(fluidXf.worldMatrix * vec4(fluidVol.EmitterOffset, 1.0f));
							if (srcWorld.y <= waterWorldY + 0.1f)
								continue;
							const vec3 velWorld = mat3(fluidXf.worldMatrix) * fluidVol.InitialVelocity;
							const f32 dropH = srcWorld.y - waterWorldY;
							const f32 disc = (std::max)(0.0f, velWorld.y * velWorld.y + 2.0f * 9.81f * dropH);
							const f32 tFall = std::clamp((velWorld.y + std::sqrt(disc)) / 9.81f, 0.0f, 5.0f);
							const vec3 impactWorld = srcWorld + velWorld * tFall + vec3(0.0f, -0.5f * 9.81f * tFall * tFall, 0.0f);
							const vec3 impactLocal = vec3(invWorld * vec4(impactWorld, 1.0f));
							if (std::abs(impactLocal.x) <= width * 0.5f && std::abs(impactLocal.z) <= length * 0.5f)
							{
								clipCfg.HasFocusOverride = true;
								clipCfg.FocusLocalXZ = vec2(impactLocal.x, impactLocal.z);
								break;
							}
						}
					}

					const vec2 snappedCenter = OceanClipmapMesh::SnapCenterXZ(camLocalXZ, clipCfg);
					hashCombine(clipCfg.RingResolution);
					hashCombine(clipCfg.RingCount);
					hashCombine(clipCfg.HasFocusOverride ? 1u : 0u);
					hashFloat(clipCfg.BaseCellSize);
					hashFloat(snappedCenter.x);
					hashFloat(snappedCenter.y);

					if (!body.CachedMesh || body.CachedSignature != sig)
					{
						std::vector<vec3> clipOutline;
						body.CachedMesh = WrapOwnedMesh(OceanClipmapMesh::BuildRenderMesh(
							clipCfg, camLocalXZ,
							[&](f32 localX, f32 localZ) -> f32
							{
								return restDepthAt(vec3(worldTransform.worldMatrix * vec4(localX, 0.0f, localZ, 1.0f)));
							},
							body.VolumeDepth > 0.0f ? &clipOutline : nullptr));
						body.CachedSignature = sig;
						if (body.VolumeDepth > 0.0f && !clipOutline.empty())
							body.CachedSkirtOutlines.assign(1u, std::move(clipOutline));
						else
							body.CachedSkirtOutlines.clear();
					}
				}
				else if (!body.CachedMesh || body.CachedSignature != sig)
				{
					const uint32 segs = std::clamp(body.Subdivisions, 2u, 128u);
					const f32 startX = -width * 0.5f;
					const f32 startZ = -length * 0.5f;
					const f32 dx = width / static_cast<f32>(segs);
					const f32 dz = length / static_cast<f32>(segs);
					std::vector<f32> depths;
					if (bakeDepth)
					{
						depths.reserve(static_cast<std::size_t>(segs + 1u) * (segs + 1u));
						for (uint32 z = 0; z <= segs; ++z)
							for (uint32 x = 0; x <= segs; ++x)
								depths.push_back(restDepthAt(vec3(worldTransform.worldMatrix * vec4(startX + static_cast<f32>(x) * dx, 0.0f, startZ + static_cast<f32>(z) * dz, 1.0f))));
					}
					body.CachedMesh = WrapOwnedMesh(TerrainUtility::CreateGridMesh(width, length, segs, segs, false, bakeDepth ? &depths : nullptr));
					body.CachedSignature = sig;
					// 격자 가장자리 정점과 같은 식으로 고리를 만든다(-Z 변을 +X로 먼저, CreateWaterSkirtMesh 약속).
					auto& outlines = body.CachedSkirtOutlines;
					outlines.assign(1u, {});
					for (uint32 i = 0; i < segs; ++i) outlines[0].emplace_back(startX + static_cast<f32>(i) * dx, 0.0f, startZ);
					for (uint32 i = 0; i < segs; ++i) outlines[0].emplace_back(startX + static_cast<f32>(segs) * dx, 0.0f, startZ + static_cast<f32>(i) * dz);
					for (uint32 i = segs; i > 0; --i) outlines[0].emplace_back(startX + static_cast<f32>(i) * dx, 0.0f, startZ + static_cast<f32>(segs) * dz);
					for (uint32 i = segs; i > 0; --i) outlines[0].emplace_back(startX, 0.0f, startZ + static_cast<f32>(i) * dz);
				}
			}

			if (!body.CachedMesh) continue;

			// 닫힌 볼륨 옆면(R6b): 새 물 경로이고 VolumeDepth > 0일 때만. 지형 밀착 강(River + ConformToTerrain)은 열린 리본이므로 옆면 스커트를 생성하지 않는다.
			const bool isConformingRiver = (body.BodyType == EWaterBodyType::River && body.ConformToTerrain);
			const bool wantsSkirt = newWaterPath && body.BodyType != EWaterBodyType::ShallowWater && !isConformingRiver && body.VolumeDepth > 0.0f;
			if (!wantsSkirt)
			{
				body.CachedSkirtMesh.reset();
				body.CachedSkirtSignature = 0;
			}
			else
			{
				uint64 skirtSig = body.CachedSignature;
				const auto skirtHash = [&skirtSig](uint64 v) { skirtSig ^= v; skirtSig *= 1099511628211ULL; };
				const auto skirtHashFloat = [&](f32 f) { uint32 b = 0; std::memcpy(&b, &f, sizeof(b)); skirtHash(b); };
				skirtHashFloat(body.VolumeDepth);
				for (int col = 0; col < 4; ++col)
					for (int row = 0; row < 4; ++row) skirtHashFloat(worldTransform.worldMatrix[col][row]);
				skirtHash(terrainSignature());

				if (body.CachedSkirtSignature != skirtSig)
				{
					const mat4 inverseWorld = glm::inverse(worldTransform.worldMatrix);
					std::vector<std::vector<vec4>> skirtOutlines;
					std::vector<std::vector<f32>> skirtDepths; // 윗줄 파도 감쇠용 정지 수심(수면 격자 가장자리와 같은 값, R6c-3)
					for (const auto& loop : body.CachedSkirtOutlines)
					{
						auto& out = skirtOutlines.emplace_back();
						auto& outDepths = skirtDepths.emplace_back();
						for (const vec3& top : loop)
						{
							const vec3 topWorld = vec3(worldTransform.worldMatrix * vec4(top, 1.0f));
							const f32 restDepth = restDepthAt(topWorld);
							const f32 drop = restDepth < noGroundDepth ? (std::max)(body.VolumeDepth, restDepth + 0.1f) : body.VolumeDepth;
							const f32 bottomWorldY = topWorld.y - drop;
							out.emplace_back(top, (inverseWorld * vec4(topWorld.x, bottomWorldY, topWorld.z, 1.0f)).y);
							outDepths.push_back(restDepth);
						}
					}
					body.CachedSkirtMesh = WrapOwnedMesh(TerrainUtility::CreateWaterSkirtMesh(skirtOutlines, &skirtDepths));
					body.CachedSkirtSignature = skirtSig;
				}
			}

			StaticDrawCommand waterCmd;
			waterCmd.mesh = body.CachedMesh.get();
			waterCmd.material = waterMat;
			waterCmd.worldMatrix = worldTransform.worldMatrix;
			waterCmd.objectId = { sceneHash, static_cast<uint32>(entt::to_integral(entity)), 0x9000u };
			waterCmd.pickingId = PickingManager::RegisterPickingEntityIfActive<WaterBodyComponent>(scene, entity);
			if (newWaterPath)
				waterCmd.customData.z = surfaceWaves ? 2.0f : 1.0f;
			// CustomData.x = 1: 정점 색 A가 정지 수심이다(파도 바다 격자·옆면, R6c-3). VS가 OceanDepthWaveScale로 파고를 줄인다.
			if (newWaterPath && surfaceWaves)
				waterCmd.customData.x = 1.0f;
			// CustomData.y: 0 열린 수면, 1 옆면, 2 닫힌 볼륨의 수면. 닫힌 볼륨은 물속 여부를 CPU 판정(UnderwaterImmersion)만으로 정한다(R6b).
			if (body.CachedSkirtMesh)
				waterCmd.customData.y = 2.0f;
			BoundingBox localBounds(body.CachedMesh->GetMin(), body.CachedMesh->GetMax());
			BoundingBox worldBounds{};
			if (TerrainUtility::ComputeChunkWorldBounds(localBounds, worldTransform.worldMatrix, worldBounds))
			{
				// 파도 정점 변위(높이·수평 모두 진폭 합 이하)만큼 넓혀 가장자리 마루가 컬링되지 않게 한다.
				if (surfaceWaves)
				{
					f32 waveReach = 0.0f;
					const auto spectrum = WaterSurface::ResolveOceanSpectrum(&scene->GetRegistry());
					for (uint32 i = 0; i < spectrum.Count; ++i)
						waveReach += spectrum.Waves[i].Amplitude;
					worldBounds.min -= vec3(waveReach);
					worldBounds.max += vec3(waveReach);
				}
				waterCmd.worldBounds = worldBounds;
			}

			for (const TargetPassEntry& target : targetPasses)
			{
				if (target.isShadow || !target.pass->IsAcceptsBlendMode(waterMat->GetBlendMode())) continue;
				renderer.SubmitStatic(waterCmd, target.pass->GetID());
			}

			// 옆면은 같은 머티리얼·파도 설정의 별도 드로우다. CustomData.y = 1이 옆면 표시(물 VS·PS).
			if (body.CachedSkirtMesh)
			{
				StaticDrawCommand skirtCmd = waterCmd;
				skirtCmd.mesh = body.CachedSkirtMesh.get();
				skirtCmd.objectId.subId = 0x9001u;
				skirtCmd.customData.y = 1.0f;
				BoundingBox skirtBounds{};
				if (TerrainUtility::ComputeChunkWorldBounds(BoundingBox(body.CachedSkirtMesh->GetMin(), body.CachedSkirtMesh->GetMax()), worldTransform.worldMatrix, skirtBounds))
				{
					// 윗줄은 수면과 같이 파도로 움직이므로 파도만큼 넓힌 수면 경계와 합친다.
					if (waterCmd.worldBounds)
					{
						skirtBounds.min = glm::min(skirtBounds.min, waterCmd.worldBounds->min);
						skirtBounds.max = glm::max(skirtBounds.max, waterCmd.worldBounds->max);
					}
					skirtCmd.worldBounds = skirtBounds;
				}
				for (const TargetPassEntry& target : targetPasses)
				{
					if (target.isShadow || !target.pass->IsAcceptsBlendMode(waterMat->GetBlendMode())) continue;
					renderer.SubmitStatic(skirtCmd, target.pass->GetID());
				}
			}
		}
	}

	if (submitTimer.Device)
	{
		for (const TargetPassEntry& target : targetPasses)
			submitTimer.Device->RecordFoliagePassMetric(target.pass->GetName(), target.foliageMetric);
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
		++terrain.ColorBakeDataVersion;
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

	std::vector<uint8> holeMask(static_cast<std::size_t>(region.Width()) * region.Height());
	const bool hasRuntimeWet = (terrain.RuntimeWaterWetMask.size() == sampleCount);
	for (uint32 row = 0; row < region.Height(); ++row)
	{
		const std::size_t srcRow = static_cast<std::size_t>(region.minY + row) * axisCount + region.minX;
		const std::size_t dstRow = static_cast<std::size_t>(row) * region.Width();
		for (uint32 col = 0; col < region.Width(); ++col)
		{
			uint8 encoded = EncodeTerrainAttributeMask(terrain.AttributeData[srcRow + col]);
			if (encoded == 0u && hasRuntimeWet && terrain.RuntimeWaterWetMask[srcRow + col] != 0u)
				encoded = 64u; // 런타임 유체 접촉 젖음(Water)
			holeMask[dstRow + col] = encoded;
		}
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
		++terrain.ColorBakeDataVersion;
		terrain.IsAttributeDirty = false;
		terrain.AttributeDirtyRegion.reset();
	}
}
