#include "Renderer.h"
#include "RenderPass.h"
#include "RenderQueueOrder.h"
#include "RHI.h"
#include "RHIPipeline.h"
#include "RHIBuffer.h"
#include "InstanceData.h"
#include "Mesh.h"
#include "MeshWinding.h"
#include "Shader.h"
#include "MaterialInterface.h"
#include "Texture.h"
#include "SamplerManager.h"
#include "FoliageRenderData.h"
#include <algorithm>
#include <chrono>
#include <unordered_map>

namespace
{
	// 그리는 동안만 값을 바꾸고 어떤 경로로 나가도 되돌린다.
	struct ScopedFlag
	{
		bool& Flag;
		bool Previous;
		ScopedFlag(bool& flag, bool value) : Flag(flag), Previous(flag) { Flag = value; }
		~ScopedFlag() { Flag = Previous; }
	};

	// 한 패스에서 씬 색 복사본을 다시 만드는 최대 횟수(굴절 머티리얼 앞마다 한 번). 전체 해상도 복사라 비싸므로 상한을 둔다.
	constexpr Engine::uint32 MaxRefractionRecopies = 3u;

	const FoliageTreeSpace* GetFoliageTreeSpace(const StaticDrawCommand& command)
	{
		return command.foliageOwner && command.foliageOwner->treeSpace
			? &*command.foliageOwner->treeSpace
			: nullptr;
	}
}

namespace
{
	// 셰이더 그래프 Shader.ObjectBounds가 읽는 메시 로컬 경계(b0, space2). 정적 메시 VS는 이 슬롯을 쓰지 않는다.
	EResult BindMeshBounds(RHI& rhi, const Mesh& mesh, const FoliageTreeSpace* treeSpace = nullptr)
	{
		if (mesh.IsSkinned()) return EResult::Success; // 스키닝 VS는 이 슬롯의 ObjectData를 읽는다
		struct MeshDrawConstants
		{
			vec4 min;
			vec4 max;
			FoliageTreeSpace tree;
		};
		static_assert(offsetof(MeshDrawConstants, tree) == 32 && sizeof(MeshDrawConstants) == 176);
		const MeshDrawConstants data{ vec4(mesh.GetMin(), 0.0f), vec4(mesh.GetMax(), 0.0f),
			treeSpace ? *treeSpace : FoliageTreeSpace{} };
		return rhi.BindConstantBuffer(&data, static_cast<uint32>(sizeof(data)), 1);
	}
}

void Renderer::SortPassCommands(const RenderPass& pass)
{
	const auto passType = pass.GetPassType();
	const auto pid = pass.GetID();
	auto staticIt = m_StaticDrawCommands.find(pid);
	if (staticIt != m_StaticDrawCommands.end() && staticIt->second.size() > 1 &&
		pass.GetSortType() != ERenderSortType::BackToFront)
	{
		auto& commands = staticIt->second;
		if (passType == ERenderPassType::Shadow)
		{
			std::sort(commands.begin(), commands.end(), [](const StaticDrawCommand& a, const StaticDrawCommand& b)
				{
					if (a.material && b.material)
					{
						// 알파로 구멍을 내는 Masked·반투명 재질은 불투명 뒤에 묶는다.
						const bool aMasked = (a.material->GetBlendMode() != EBlendMode::Opaque);
						const bool bMasked = (b.material->GetBlendMode() != EBlendMode::Opaque);
						if (aMasked != bMasked)
							return aMasked < bMasked;
						if (a.material->GetCullMode() != b.material->GetCullMode())
							return a.material->GetCullMode() < b.material->GetCullMode();
						if (a.material->GetFrontFace() != b.material->GetFrontFace())
							return a.material->GetFrontFace() < b.material->GetFrontFace();
						if (aMasked && a.material != b.material)
							return std::less<MaterialInterface*>{}(a.material, b.material);
					}
					if (a.mesh != b.mesh)
						return std::less<Mesh*>{}(a.mesh, b.mesh);

					if (a.mirrored != b.mirrored)
						return a.mirrored < b.mirrored;

					const auto* aTreeSpace = GetFoliageTreeSpace(a);
					const auto* bTreeSpace = GetFoliageTreeSpace(b);

					if (aTreeSpace != bTreeSpace)
						return std::less<const FoliageTreeSpace*>{}(aTreeSpace, bTreeSpace);

					return std::less<MaterialInterface*>{}(a.material, b.material);
				});
		}
		else
		{
			std::sort(commands.begin(), commands.end(), [passType](const StaticDrawCommand& a, const StaticDrawCommand& b)
				{
					if (a.material != b.material)
					{
						if (a.material && b.material)
						{
							const Shader* aPS = a.material->GetPixelShader(passType);
							const Shader* bPS = b.material->GetPixelShader(passType);
							if (aPS != bPS) return std::less<const Shader*>{}(aPS, bPS);

							const Shader* aVS = a.material->GetVertexShader(passType);
							const Shader* bVS = b.material->GetVertexShader(passType);
							if (aVS != bVS) return std::less<const Shader*>{}(aVS, bVS);

							if (a.material->GetBlendMode() != b.material->GetBlendMode())
								return a.material->GetBlendMode() < b.material->GetBlendMode();
							if (a.material->GetCullMode() != b.material->GetCullMode())
								return a.material->GetCullMode() < b.material->GetCullMode();
							if (a.material->GetFillMode() != b.material->GetFillMode())
								return a.material->GetFillMode() < b.material->GetFillMode();
							if (a.material->GetDepthMode() != b.material->GetDepthMode())
								return a.material->GetDepthMode() < b.material->GetDepthMode();
							if (a.material->GetFrontFace() != b.material->GetFrontFace())
								return a.material->GetFrontFace() < b.material->GetFrontFace();
						}
						return std::less<MaterialInterface*>{}(a.material, b.material);
					}
					if (a.mesh != b.mesh)
						return std::less<Mesh*>{}(a.mesh, b.mesh);

					if (a.mirrored != b.mirrored)
						return a.mirrored < b.mirrored;

					return std::less<const FoliageTreeSpace*>{}(
						GetFoliageTreeSpace(a),
						GetFoliageTreeSpace(b));
				});
		}
	}
	const auto spriteIt = m_SpriteDrawCommands.find(pid);
	if (spriteIt != m_SpriteDrawCommands.end() && passType == ERenderPassType::Geometry &&
		pass.GetSortType() == ERenderSortType::FrontToBack)
		RenderQueueOrder::SortGeometrySprites(spriteIt->second);
}

EResult Renderer::RenderMeshes(const vector<StaticDrawCommand>& commands, RenderPass* renderPass, const Frustum* frustum)
{
	if (!m_RHI || !renderPass)
		return EResult::Fail;

	if (commands.empty())
		return EResult::Success;

	RHIPipelineDesc pipelineDesc;
	const EResult prepareResult = PreparePassPipelineDesc(renderPass, pipelineDesc);
	if (IsFailure(prepareResult))
		return prepareResult;

	const ERenderPassType passType = renderPass->GetPassType();
	const ScopedFlag orderIndependentScope(m_OrderIndependentDraw, renderPass->IsOrderIndependent());
	const ScopedFlag shadowTransmittanceScope(m_ShadowTransmittanceDraw, renderPass->IsShadowTransmittance());
	MaterialInterface* lastMaterial = nullptr;
	Mesh* lastMesh = nullptr;
	RHIPipeline* lastPipeline = nullptr;

	bool lastMirrored = false;

	MaterialInterface* batchMaterial = nullptr;
	Mesh* batchMesh = nullptr;
	bool batchMirrored = false;
	const FoliageTreeSpace* batchTreeSpace = nullptr;
	vector<InstanceData> instanceBatch;
	instanceBatch.reserve(128);

	// 다층 굴절: 반투명 패스에서 이미 그린 반투명이 있으면 굴절 머티리얼 앞에서 씬 색 복사본을 다시 만들어 앞 층까지 굴절시킨다.
	// 색을 지우지 않는 패스에서만 쓴다(패스를 다시 열 때 Load여야 한다).
	const bool recopyEnabled = static_cast<bool>(m_PassStateRebind) && renderPass->HasPrePassCopy() && !renderPass->IsOrderIndependent() &&
		renderPass->GetLoadOperation() == ERenderPassLoadOperation::RPLO_Load && renderPass->GetStencilLoadOperation() == ERenderPassLoadOperation::RPLO_Load;
	bool drewSinceCopy = false;
	uint32 recopies = 0;

	// Resolve inherited shadow shaders too. Batching and binding must agree on material-dependent draws.
	const auto needsShadowMaterial = [this](Mesh* mesh, MaterialInterface* material)
		{
			return UsesMaskedShadow(mesh, material) || material->GetVertexShader(ERenderPassType::Shadow) ||
				material->GetPixelShader(ERenderPassType::Shadow);
		};

	auto flushBatch = [&]() -> EResult
		{
			if (instanceBatch.empty() || !batchMesh || !batchMaterial)
				return EResult::Success;

			if (recopyEnabled && drewSinceCopy && recopies < MaxRefractionRecopies && RefractsSceneColor(batchMaterial, passType))
			{
				const EResult recopyResult = RecopySceneColor(renderPass);
				if (IsFailure(recopyResult))
					return recopyResult;
				++recopies;
				drewSinceCopy = false;
				// 패스를 다시 열어 파이프라인·머티리얼·메시 바인딩이 사라졌다.
				lastMaterial = nullptr;
				lastMesh = nullptr;
				lastPipeline = nullptr;
			}

			const bool sameMeshPipelineSignature = (batchMaterial == lastMaterial && lastMesh != nullptr && lastPipeline != nullptr &&
				batchMirrored == lastMirrored &&
				batchMesh->IsSkinned() == lastMesh->IsSkinned() &&
				batchMesh->GetTopology() == lastMesh->GetTopology() &&
				batchMesh->GetInputLayoutDescs() == lastMesh->GetInputLayoutDescs());

			if (!sameMeshPipelineSignature)
			{
				const auto bindResult = BindMeshPipeline(batchMesh, batchMaterial, passType, pipelineDesc, &lastPipeline, batchMirrored);
				if (bindResult != EResult::Success)
				{
					// [결함 격리]: 특정 머티리얼 오류로 전체 프레임 렌더링이 멈추지 않도록 해당 배치만 스킵
					TraceShadowBatch(static_cast<uint32>(instanceBatch.size()), true);
					instanceBatch.clear();
					return EResult::Success;
				}
				lastMirrored = batchMirrored;
			}
			if (batchMaterial != lastMaterial)
			{
				const bool needsMaterialBind = (passType != ERenderPassType::Shadow) ||
					needsShadowMaterial(batchMesh, batchMaterial);
				if (needsMaterialBind && batchMaterial->Bind(2) != EResult::Success)
				{
					TraceShadowBatch(static_cast<uint32>(instanceBatch.size()), true);
					instanceBatch.clear();
					return EResult::Success;
				}
				lastMaterial = batchMaterial;
			}

			if (batchMesh != lastMesh)
			{
				if (IsFailure(batchMesh->Bind(0)))
					return EResult::Fail;
				lastMesh = batchMesh;
			}

			const uint32 instanceCount = static_cast<uint32>(instanceBatch.size());
			if (IsFailure(BindMeshBounds(*m_RHI, *batchMesh, batchTreeSpace)) ||
				IsFailure(m_RHI->BindInstanceBuffer(instanceBatch.data(), instanceCount, sizeof(InstanceData))))
				return EResult::Fail;

			const EResult result = batchMesh->GetIndexBuffer()
				? m_RHI->DrawIndexedInstanced(batchMesh->GetIndexCount(), instanceCount)
				: m_RHI->DrawInstanced(batchMesh->GetVertexCount(), instanceCount);

			TraceShadowBatch(instanceCount, IsFailure(result));
			drewSinceCopy = true;
			instanceBatch.clear();
			return result;
		};

	// Each cascade/face has a different frustum. Reuse bounds only within this call.
	const FoliageDrawSource* previousSource = nullptr;
	enum class SourceVisibility { Unchecked, Outside, Inside, Partial };
	auto visibility = SourceVisibility::Unchecked;
	for (const auto& command : commands)
	{
		Mesh* mesh = command.mesh;
		MaterialInterface* material = command.material;

		if (!mesh || !material)
			return EResult::Fail;

		if (frustum && command.worldBounds)
		{
			const auto* source = command.foliageOwner.get();
			if (passType == ERenderPassType::Shadow && source && source->bounds)
			{
				if (source != previousSource)
				{
					previousSource = source;
					visibility = SourceVisibility::Unchecked;
				}
				else if (visibility == SourceVisibility::Unchecked)
				{
					const auto& bounds = *source->bounds;
					if (!bounds.IsValid())
						visibility = SourceVisibility::Partial;
					else if (!FrustumCuller::TestBoundingBox(*frustum, bounds))
						visibility = SourceVisibility::Outside;
					else
						visibility = FrustumCuller::ContainsBoundingBox(*frustum, bounds)
							? SourceVisibility::Inside : SourceVisibility::Partial;
				}
				if (visibility == SourceVisibility::Outside)
					continue;
			}
			else
			{
				previousSource = nullptr;
				visibility = SourceVisibility::Unchecked;
			}
			if (visibility != SourceVisibility::Inside && !FrustumCuller::TestBoundingBox(*frustum, *command.worldBounds))
				continue;
		}

		// 지형(Heightfield) 등 단일 드로우 특수 객체 처리
		if (command.heightfield)
		{
			if (IsFailure(flushBatch()))
				return EResult::Fail;

			batchMaterial = nullptr;
			batchMesh = nullptr;
			batchTreeSpace = nullptr;

			const bool isTerrainGrid = (command.heightfield->gridMesh != nullptr);
			if (material != lastMaterial || mesh != lastMesh || command.mirrored != lastMirrored)
			{
				if (IsFailure(BindMeshPipeline(mesh, material, passType, pipelineDesc, &lastPipeline, command.mirrored, isTerrainGrid)))
					return EResult::Fail;
				lastMirrored = command.mirrored;
			}

			if (material != lastMaterial)
			{
				if (IsFailure(material->Bind(2)))
					return EResult::Fail;
				lastMaterial = material;
			}

			const auto& heightfield = *command.heightfield;
			RHISampler* sampler = SamplerManager::Get().GetDefaultSampler();
			if (!heightfield.heightmap || !heightfield.splatmap || !sampler)
				return EResult::Fail;

			// 높이맵·스플랫·구멍 마스크·레이어 노멀은 머티리얼 텍스처 범위(t0~t7, space1, 셰이더 그래프가 씀) 밖의 space3에 둔다.
			// space3 샘플러는 s0~s7뿐이라 슬롯 16 이상은 텍스처만 묶는다(셰이더는 Load 또는 space1 샘플러로 읽는다).
			if (IsFailure(m_RHI->BindTexture(heightfield.heightmap.get(), TerrainHeightmapSlot)) ||
				IsFailure(m_RHI->BindTexture(heightfield.splatmap.get(), TerrainSplatSlot)))
				return EResult::Fail;
			// 레이어 4~7 가중치, 구멍 마스크, 레이어 알베도(t8~t15, space1), 레이어 노멀(t0~t7, space3).
			if (heightfield.splatmapExtra && IsFailure(m_RHI->BindTexture(heightfield.splatmapExtra.get(), TerrainSplatExtraSlot)))
				return EResult::Fail;
			if (heightfield.holeMask && IsFailure(m_RHI->BindTexture(heightfield.holeMask.get(), TerrainHoleMaskSlot)))
				return EResult::Fail;
			for (uint32 layer = 0; layer < HeightfieldDrawData::MaxLayers; ++layer)
			{
				if (heightfield.layerTextures[layer] &&
					IsFailure(m_RHI->BindTextureSampler(heightfield.layerTextures[layer], sampler, 8 + layer)))
					return EResult::Fail;
				if (heightfield.layerNormalTextures[layer] &&
					IsFailure(m_RHI->BindTexture(heightfield.layerNormalTextures[layer], TerrainLayerNormalBaseSlot + layer)))
					return EResult::Fail;
				if (heightfield.layerOrmhTextures[layer] &&
					IsFailure(m_RHI->BindTexture(heightfield.layerOrmhTextures[layer], TerrainLayerOrmhBaseSlot + layer)))
					return EResult::Fail;
			}

			// 지형 드로우만 SceneUBO 뒤에 레이어 상수를 붙인다. VS·그림자·모션 벡터 셰이더는 앞 96바이트(ObjectData)만 읽는다.
			// terrainPS.hlsl의 TerrainObjectData와 배치가 같아야 한다(BINDING_LAYOUT.md).
			struct TerrainObjectData
			{
				SceneUBO object;
				vec4 layerTiling[2];                                // 레이어 0~7 반복 길이(m)
				vec4 layerTint[HeightfieldDrawData::MaxLayers];     // 레이어 색 배율
				vec4 layerPbrParams[HeightfieldDrawData::MaxLayers]; // z: 노멀 유무, w: bit 0 ORMH, bit 1 Triplanar, bit 2 BC5, bit 3 StochasticTiling
				vec4 terrainShadingParams;                          // x: HeightBlendContrast, y: MacroTilingScale, z: MacroStart, w: MacroEnd
				vec4 terrainShadingExtra;                           // x: MacroBlendStrength, y: CliffCosEnd, z: CliffCosStart, w: CliffLayerIndex(<0 disabled)
			};
			static_assert(offsetof(TerrainObjectData, layerTiling) == 96);
			static_assert(offsetof(TerrainObjectData, layerPbrParams) == 256);
			static_assert(offsetof(TerrainObjectData, terrainShadingParams) == 384);
			static_assert(sizeof(TerrainObjectData) == 416);

			TerrainObjectData objectData{};
			objectData.object.worldMatrix = command.worldMatrix;
			objectData.object.pickingData.x = static_cast<float>(command.pickingId);
			uint32 normalNeighborMask = 0;
			if (passType == ERenderPassType::Geometry && heightfield.normalNeighbors)
			{
				for (uint32 edge = 0; edge < heightfield.normalNeighbors->size(); ++edge)
				{
					const auto& map = (*heightfield.normalNeighbors)[edge];
					if (!map) continue;
					if (IsFailure(m_RHI->BindTexture(map.get(), TerrainNormalNeighborBaseSlot + edge)))
						return EResult::Fail;
					normalNeighborMask |= 1u << edge;
				}
			}
			objectData.object.heightfieldData = vec4(heightfield.maxHeight, heightfield.cellSpacing.x,
				heightfield.cellSpacing.y, static_cast<f32>(normalNeighborMask));
			for (uint32 layer = 0; layer < HeightfieldDrawData::MaxLayers; ++layer)
			{
				objectData.layerTiling[layer / 4][layer % 4] = heightfield.layerTiling[layer];
				objectData.layerTint[layer] = heightfield.layerTints[layer];
				objectData.layerPbrParams[layer] = heightfield.layerPbrParams[layer];
			}
			objectData.terrainShadingParams = heightfield.shadingParams;
			objectData.terrainShadingExtra = heightfield.shadingExtra;

			lastMaterial = nullptr;

			if (IsFailure(m_RHI->BindConstantBuffer(&objectData, sizeof(objectData), 1)))
				return EResult::Fail;

			if (mesh != lastMesh)
			{
				if (IsFailure(mesh->Bind(0)))
					return EResult::Fail;
				lastMesh = mesh;
			}

			EResult result = EResult::Success;
			if (isTerrainGrid)
			{
				result = mesh->GetIndexBuffer()
					? m_RHI->DrawIndexed(mesh->GetIndexCount())
					: m_RHI->Draw(mesh->GetVertexCount());
			}
			else
			{
				InstanceData inst{};
				inst.worldMatrix = command.worldMatrix;
				inst.pickingData = vec4(static_cast<float>(command.pickingId), command.receiveDecals ? 0.f : 1.f, command.distanceFade, command.foliageData);
				inst.customData = command.customData;
				if (IsFailure(m_RHI->BindInstanceBuffer(&inst, 1, sizeof(InstanceData))))
					return EResult::Fail;
				result = mesh->GetIndexBuffer()
					? m_RHI->DrawIndexedInstanced(mesh->GetIndexCount(), 1)
					: m_RHI->DrawInstanced(mesh->GetVertexCount(), 1);
			}

			if (IsFailure(result))
				return result;

			continue;
		}

		// 일반 정적 메시 배칭 플러시 판정:
		// 1) 메시가 달라진 경우 무조건 플러시
		// 2) 일반 패스(Geometry 등): 머티리얼이 달라지면 플러시
		// 3) 섀도우 패스: 깊이 전용 렌더링이므로 CullMode와 FrontFace가 일치하면 서로 다른 머티리얼이라도 단일 인스턴스 배치로 병합 허용
		//    단, 텍스처로 구멍을 내는 Masked 재질은 머티리얼이 다르면 병합하지 않음
		// 4) 동적 링 버퍼 오버플로 방지를 위한 최대 배치 인스턴스 수(1024) 도달 시 분할 플러시
		const bool isShadowPass = (passType == ERenderPassType::Shadow);
		bool needsFlush = false;
		const FoliageTreeSpace* treeSpace = GetFoliageTreeSpace(command);

		if (batchMesh)
		{
			// 감긴 방향이 다르면 앞면 방향이 다른 파이프라인이 필요하다.
			if (mesh != batchMesh || command.mirrored != batchMirrored || treeSpace != batchTreeSpace)
			{
				needsFlush = true;
			}
			else if (!isShadowPass)
			{
				if (material != batchMaterial)
					needsFlush = true;
			}
			else
			{
				if (batchMaterial && material)
				{
					if (material->GetCullMode() != batchMaterial->GetCullMode() ||
						material->GetFrontFace() != batchMaterial->GetFrontFace())
					{
						needsFlush = true;
					}
					else if (material != batchMaterial &&
						(needsShadowMaterial(mesh, material) || needsShadowMaterial(batchMesh, batchMaterial)))
					{
						needsFlush = true;
					}
				}
			}

			if (!needsFlush && instanceBatch.size() >= 1024)
			{
				needsFlush = true;
			}
		}

		if (needsFlush)
		{
			if (IsFailure(flushBatch()))
				return EResult::Fail;

			batchMaterial = material;
			batchMesh = mesh;
			batchMirrored = command.mirrored;
			batchTreeSpace = treeSpace;
		}
		else if (!batchMesh)
		{
			batchMaterial = material;
			batchMesh = mesh;
			batchMirrored = command.mirrored;
			batchTreeSpace = treeSpace;
		}

		InstanceData inst{};
		inst.worldMatrix = command.worldMatrix;
		inst.pickingData.x = static_cast<float>(command.pickingId);
		inst.pickingData.y = command.receiveDecals ? 0.0f : 1.0f;
		inst.pickingData.z = command.distanceFade;
		inst.pickingData.w = command.foliageData;
		inst.customData = command.customData;
		instanceBatch.push_back(inst);
	}

	// 잔여 배치 최종 플러시
	return flushBatch();
}

EResult Renderer::RenderMeshesGpuDriven(const vector<StaticDrawCommand>& commands, RenderPass* renderPass, const Frustum& frustum)
{
	if (!m_RHI || !renderPass)
		return EResult::Fail;

	if (commands.empty())
		return EResult::Success;

	// 컬링은 아무 드로우도 기록하기 전에 끝나므로, 실패하면 CPU 기준 경로가 그대로 전체를 그린다.
	GpuDrivenCullResult cull;
	if (!IsSuccess(m_GpuDrivenGeometry.Cull(commands, frustum, cull)) || cull.batches.empty())
		return RenderMeshes(commands, renderPass, &frustum);

	const EResult drawn = DrawGpuDrivenBatches(cull, renderPass);
	if (IsFailure(drawn) || cull.leftover.empty()) return drawn;
	return RenderMeshes(cull.leftover, renderPass, &frustum);
}

EResult Renderer::RenderFoliageBatches(const vector<FoliageDrawBatch>& batches, RenderPass* pass, const CameraBuffer& camera)
{
	const Frustum frustum = FrustumCuller::ExtractFrustum(camera.viewProjMatrix);
	const bool isShadow = pass->GetPassType() == ERenderPassType::Shadow;
	RHITexture* hizTexture = nullptr;
	const mat4* prevViewProj = nullptr;
	RHITexture* trailTexture = nullptr;
	if (!isShadow)
	{
		const auto hizIt = m_FoliageHiZ.find(pass->GetID());
		if (hizIt != m_FoliageHiZ.end() && hizIt->second.texture)
		{
			hizTexture = hizIt->second.texture;
			prevViewProj = &hizIt->second.prevViewProj;
		}
		const auto trailIt = m_FoliageTrail.find(pass->GetID());
		if (trailIt != m_FoliageTrail.end() && trailIt->second)
			trailTexture = trailIt->second;
	}
	constexpr uint32 FoliageTrailSlot = MAX_MATERIAL_TEXTURE_SLOTS + 23;

	vector<StaticDrawCommand> fallback;
	vector<GpuDrivenCullResult> gpuCulls;
	gpuCulls.reserve(batches.size());

	// Pass 1 (Compute): 가시 식생 배치의 GPU 컬링을 연속 실행해 Compute↔Graphics 전환 스톨을 최소화한다.
	for (const auto& batch : batches)
	{
		if (!batch.source || batch.source->instances.empty())
			continue;

		const auto& source = *batch.source;
		const vec3 lodEye = batch.lodEye.value_or(camera.cameraPosition);
		const vec2 activeRange = (isShadow && source.shadowRange && source.shadowRange->x > 0.0f) ? *source.shadowRange : source.range;

		if (source.bounds)
		{
			if (!FrustumCuller::TestBoundingBox(frustum, *source.bounds))
				continue;

			const vec3 closest = glm::clamp(
				lodEye, source.bounds->min, source.bounds->max);

			const vec3 delta = closest - lodEye;

			if (activeRange.x > 0.0f &&
				glm::dot(delta, delta) > activeRange.x * activeRange.x)
			{
				continue;
			}
		}

		GpuDrivenCullResult cull;
		if ((m_GpuDrivenGeometryEnabled || batch.allowGpu) &&
			m_GpuDrivenGeometry.CullFoliage(batch, frustum, lodEye, cull, isShadow, hizTexture, prevViewProj)
			== EResult::Success)
		{
			gpuCulls.emplace_back(std::move(cull));
			continue;
		}

		AppendFoliageCpuDraws(
			batch, &lodEye, isShadow, fallback, isShadow, &frustum);
	}

	// Pass 1 종료 후 Compute에서 바인딩한 Hi-Z·입력 스토리지 버퍼를 일괄 정리한다(배치마다 반복 해제/재바인딩 방지).
	if (!gpuCulls.empty())
	{
		if (hizTexture)
			m_RHI->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0);
		m_RHI->BindStorageBuffer(nullptr, 0);
	}

	// Pass 2 (Graphics): 수집된 GPU 간접 드로우 항목을 (material, mesh, mirrored, treeSpace) 순으로 정렬해
	// PSO·머티리얼·메시·메시경계·지속자국 텍스처 바인딩을 셀 간 재사용한다.
	if (!gpuCulls.empty())
	{
		struct FoliageGpuDrawItem
		{
			uint32 cullIndex;
			uint32 batchIndex;
		};
		vector<FoliageGpuDrawItem> drawItems;
		drawItems.reserve(gpuCulls.size() * 2u);
		for (uint32 ci = 0; ci < static_cast<uint32>(gpuCulls.size()); ++ci)
		{
			const uint32 bCount = static_cast<uint32>(gpuCulls[ci].batches.size());
			for (uint32 bi = 0; bi < bCount; ++bi)
				drawItems.push_back({ ci, bi });
		}

		std::sort(drawItems.begin(), drawItems.end(),
			[&gpuCulls](const FoliageGpuDrawItem& lhs, const FoliageGpuDrawItem& rhs)
			{
				const GpuDrivenBatch& a = gpuCulls[lhs.cullIndex].batches[lhs.batchIndex];
				const GpuDrivenBatch& b = gpuCulls[rhs.cullIndex].batches[rhs.batchIndex];
				if (a.material != b.material) return std::less<MaterialInterface*>{}(a.material, b.material);
				if (a.mesh != b.mesh) return std::less<Mesh*>{}(a.mesh, b.mesh);
				if (a.mirrored != b.mirrored) return a.mirrored < b.mirrored;
				return std::less<const FoliageTreeSpace*>{}(a.treeSpace, b.treeSpace);
			});

		RHIPipelineDesc pipelineDesc;
		const EResult prepareResult = PreparePassPipelineDesc(pass, pipelineDesc);
		if (IsFailure(prepareResult))
			return prepareResult;

		const ERenderPassType passType = pass->GetPassType();
		MaterialInterface* lastMaterial = nullptr;
		Mesh* lastMesh = nullptr;
		Mesh* lastBoundsMesh = nullptr;
		const FoliageTreeSpace* lastTreeSpace = nullptr;
		RHIPipeline* lastPipeline = nullptr;
		bool lastMirrored = false;

		if (trailTexture)
			m_RHI->BindTexture(trailTexture, FoliageTrailSlot);

		EResult drawStatus = EResult::Success;
		for (const FoliageGpuDrawItem& item : drawItems)
		{
			const GpuDrivenCullResult& cull = gpuCulls[item.cullIndex];
			const GpuDrivenBatch& batch = cull.batches[item.batchIndex];

			const bool sameMeshPipelineSignature = (batch.material == lastMaterial && lastMesh != nullptr && lastPipeline != nullptr &&
				batch.mirrored == lastMirrored &&
				batch.mesh->IsSkinned() == lastMesh->IsSkinned() &&
				batch.mesh->GetTopology() == lastMesh->GetTopology() &&
				batch.mesh->GetInputLayoutDescs() == lastMesh->GetInputLayoutDescs());

			if (!sameMeshPipelineSignature)
			{
				if (BindMeshPipeline(batch.mesh, batch.material, passType, pipelineDesc, &lastPipeline, batch.mirrored) != EResult::Success)
					continue;
				lastMirrored = batch.mirrored;
			}
			if (batch.material != lastMaterial)
			{
				if (batch.material->Bind(2) != EResult::Success)
					continue;
				lastMaterial = batch.material;
			}
			if (batch.mesh != lastMesh)
			{
				if (IsFailure(batch.mesh->Bind(0)))
				{
					drawStatus = EResult::Fail;
					break;
				}
				lastMesh = batch.mesh;
			}
			if (batch.mesh != lastBoundsMesh || batch.treeSpace != lastTreeSpace)
			{
				if (IsFailure(BindMeshBounds(*m_RHI, *batch.mesh, batch.treeSpace)))
				{
					drawStatus = EResult::Fail;
					break;
				}
				lastBoundsMesh = batch.mesh;
				lastTreeSpace = batch.treeSpace;
			}
			if (IsFailure(m_RHI->BindInstanceBuffer(cull.instanceBuffer, batch.firstCandidate * static_cast<uint32>(sizeof(InstanceData)))) ||
				IsFailure(m_RHI->DrawIndexedInstancedIndirect(cull.argumentBuffer, item.batchIndex * RHI::INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE)))
			{
				drawStatus = EResult::Fail;
				break;
			}
		}

		if (trailTexture)
			m_RHI->BindTexture(nullptr, FoliageTrailSlot);
		if (IsFailure(drawStatus))
			return drawStatus;
	}

	std::sort(fallback.begin(), fallback.end(),
		[](const StaticDrawCommand& a, const StaticDrawCommand& b)
		{
			if (a.material != b.material)
				return std::less<MaterialInterface*>{}(a.material, b.material);

			if (a.mesh != b.mesh)
				return std::less<Mesh*>{}(a.mesh, b.mesh);

			if (a.mirrored != b.mirrored)
				return a.mirrored < b.mirrored;

			return std::less<const FoliageTreeSpace*>{}(
				GetFoliageTreeSpace(a), GetFoliageTreeSpace(b));
		});

	if (fallback.empty())
		return EResult::Success;
	if (trailTexture)
		m_RHI->BindTexture(trailTexture, FoliageTrailSlot);
	const EResult fallbackResult = RenderMeshes(fallback, pass, &frustum);
	if (trailTexture)
		m_RHI->BindTexture(nullptr, FoliageTrailSlot);
	return fallbackResult;
}

EResult Renderer::DrawGpuDrivenBatches(const GpuDrivenCullResult& cull, RenderPass* renderPass)
{
	RHIPipelineDesc pipelineDesc;
	const EResult prepareResult = PreparePassPipelineDesc(renderPass, pipelineDesc);
	if (IsFailure(prepareResult))
		return prepareResult;

	const ERenderPassType passType = renderPass->GetPassType();
	MaterialInterface* lastMaterial = nullptr;
	Mesh* lastMesh = nullptr;
	RHIPipeline* lastPipeline = nullptr;
	bool lastMirrored = false;

	// 배치마다 RenderMeshes의 flushBatch와 같은 바인딩을 한 뒤, 인스턴스 수만 GPU가 정한 간접 드로우를 낸다.
	for (uint32 batchIndex = 0; batchIndex < cull.batches.size(); ++batchIndex)
	{
		const GpuDrivenBatch& batch = cull.batches[batchIndex];

		const bool sameMeshPipelineSignature = (batch.material == lastMaterial && lastMesh != nullptr && lastPipeline != nullptr &&
			batch.mirrored == lastMirrored &&
			batch.mesh->IsSkinned() == lastMesh->IsSkinned() &&
			batch.mesh->GetTopology() == lastMesh->GetTopology() &&
			batch.mesh->GetInputLayoutDescs() == lastMesh->GetInputLayoutDescs());

		if (!sameMeshPipelineSignature)
		{
			if (BindMeshPipeline(batch.mesh, batch.material, passType, pipelineDesc, &lastPipeline, batch.mirrored) != EResult::Success)
				continue; // [결함 격리]: CPU 경로와 같이 해당 배치만 건너뛴다.
			lastMirrored = batch.mirrored;
		}
		if (batch.material != lastMaterial)
		{
			if (batch.material->Bind(2) != EResult::Success)
				continue;
			lastMaterial = batch.material;
		}
		if (batch.mesh != lastMesh)
		{
			if (IsFailure(batch.mesh->Bind(0)))
				return EResult::Fail;
			lastMesh = batch.mesh;
		}

		if (IsFailure(BindMeshBounds(*m_RHI, *batch.mesh, batch.treeSpace)) ||
			IsFailure(m_RHI->BindInstanceBuffer(cull.instanceBuffer, batch.firstCandidate * static_cast<uint32>(sizeof(InstanceData)))))
			return EResult::Fail;
		if (IsFailure(m_RHI->DrawIndexedInstancedIndirect(cull.argumentBuffer, batchIndex * RHI::INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE)))
			return EResult::Fail;
	}

	return EResult::Success;
}

EResult Renderer::RenderSkinnedMeshes(f32 dt, vector<SkinnedDrawCommand>& commands, ERenderSortType sortType, RenderPass* renderPass)
{
	if (!m_RHI || !renderPass) return EResult::Fail;
	if (commands.empty()) return EResult::Success;
	RHIPipelineDesc pipelineDesc;
	const EResult prepareResult = PreparePassPipelineDesc(renderPass, pipelineDesc);
	if (IsFailure(prepareResult)) return prepareResult;
	const ERenderPassType passType = renderPass->GetPassType();
	const ScopedFlag orderIndependentScope(m_OrderIndependentDraw, renderPass->IsOrderIndependent());
	const ScopedFlag shadowTransmittanceScope(m_ShadowTransmittanceDraw, renderPass->IsShadowTransmittance());
	MaterialInterface* lastMaterial = nullptr;
	Mesh* lastMesh = nullptr;
	bool lastMirrored = false;
	static const vector<mat4> s_IdentityBones(256, glm::identity<mat4>());

	for (auto& command : commands)
	{
		if (!command.mesh || !command.material) continue;
		const bool mirrored = IsMirroredTransform(command.worldMatrix);
		if (command.material != lastMaterial || command.mesh != lastMesh || mirrored != lastMirrored)
		{
			if (IsFailure(BindMeshPipeline(command.mesh, command.material, passType, pipelineDesc, nullptr, mirrored)))
			{
				// [결함 격리]: 정적 RenderMeshes와 동일하게 문제 머티리얼 드로우만 건너뛰고 전체 프레임 중단을 방지
				lastMaterial = nullptr;
				lastMesh = nullptr;
				continue;
			}
			lastMirrored = mirrored;
		}
		if (command.material != lastMaterial)
		{
			if (IsFailure(command.material->Bind(2)))
			{
				lastMaterial = nullptr;
				continue;
			}
			lastMaterial = command.material;
		}
		// 드로우별 머티리얼 상수 버퍼 바인딩 (slot 2: b0, space3)
		// 머티리얼을 공유하더라도 개별 드로우의 상수(피격 발광, 파라미터 오버라이드 등)가 독립 적용되도록 보장
		MaterialConstants drawConstants = command.materialConstants;
		if (drawConstants.materialFlags == 0 && command.material)
		{
			command.material->BuildMaterialConstants(drawConstants);
		}
		if (IsFailure(m_RHI->BindConstantBuffer(&drawConstants, sizeof(MaterialConstants), 2)))
			return EResult::Fail;
		if (command.mesh != lastMesh)
		{
			if (IsFailure(command.mesh->Bind(0)))
				return EResult::Fail;
			lastMesh = command.mesh;
		}
		// 1. 오브젝트 상수 버퍼 (월드 행렬 등) 바인딩: b0, space2 (Root Parameter [3])
		SceneUBO objectData{};
		objectData.worldMatrix = command.worldMatrix;
		objectData.pickingData.x = static_cast<float>(command.pickingId);
		objectData.pickingData.y = command.receiveDecals ? 0.0f : 1.0f;
		objectData.heightfieldData = command.surfaceWetness;
		if (IsFailure(m_RHI->BindConstantBuffer(&objectData, sizeof(objectData), 1)))
			return EResult::Fail;
		// 2. 뼈 행렬 StructuredBuffer 바인딩 (최소 256개 본 크기 보장으로 GPU OOB 원천 차단)
		static vector<mat4> s_BoneUploadBuffer(256, glm::identity<mat4>());
		if (command.boneMatrices && !command.boneMatrices->empty())
		{
			const size_t copyCount = std::min(command.boneMatrices->size(), s_BoneUploadBuffer.size());
			std::memcpy(s_BoneUploadBuffer.data(), command.boneMatrices->data(), copyCount * sizeof(mat4));
			if (copyCount < s_BoneUploadBuffer.size())
			{
				std::fill(s_BoneUploadBuffer.begin() + copyCount, s_BoneUploadBuffer.end(), glm::identity<mat4>());
			}
			if (IsFailure(m_RHI->BindInstanceBuffer(s_BoneUploadBuffer.data(), static_cast<uint32>(s_BoneUploadBuffer.size()), sizeof(mat4))))
				return EResult::Fail;
		}
		else
		{
			if (IsFailure(m_RHI->BindInstanceBuffer(s_IdentityBones.data(), static_cast<uint32>(s_IdentityBones.size()), sizeof(mat4))))
				return EResult::Fail;
		}
		// 3. 인덱스 드로우
		const EResult drawResult = command.mesh->GetIndexBuffer()
			? m_RHI->DrawIndexed(command.mesh->GetIndexCount())
			: m_RHI->Draw(command.mesh->GetVertexCount());
		if (IsFailure(drawResult))
			return drawResult;
	}
	return EResult::Success;
}
