#include "Renderer.h"
#include "RenderPass.h"
#include "RHI.h"
#include "RHIPipeline.h"
#include "RHIBuffer.h"
#include "PipelineManager.h"
#include "SamplerManager.h"
#include "InstanceData.h"
#include "Mesh.h"
#include "Shader.h"
#include "MaterialInterface.h"
#include "Texture.h"
#include "MotionHistory.h"
#include "FoliageRenderData.h"
#include <algorithm>

EResult Renderer::RenderMotionVectors(const MotionVectorInfo& info, MotionHistory& history, RenderPass* renderPass)
{
	if (!m_RHI || !renderPass) return EResult::InvalidArgument;

	static const vector<StaticDrawCommand> noStatic;
	static const vector<SkinnedDrawCommand> noSkinned;
	const auto findStatic = [&](RenderPassID passID) -> const vector<StaticDrawCommand>&
		{
			const auto it = m_StaticDrawCommands.find(passID);
			return it != m_StaticDrawCommands.end() ? it->second : noStatic;
		};
	const auto findSkinned = [&](RenderPassID passID) -> const vector<SkinnedDrawCommand>&
		{
			const auto it = m_SkinnedDrawCommands.find(passID);
			return it != m_SkinnedDrawCommands.end() ? it->second : noSkinned;
		};
	// 반투명 단계는 반투명 패스에 제출된 물체를, 불투명 단계는 Geometry 패스에 제출된 물체를 그린다.
	const RenderPassID sourcePass = info.translucentPhase ? info.transparentPass : info.geometryPass;
	const auto& staticCommands = findStatic(sourcePass);
	const auto& skinnedCommands = findSkinned(sourcePass);

	// 스킨드와 정적 컴포넌트를 함께 가진 엔티티, 같은 엔티티의 불투명·반투명 서브메시를 구분한다.
	constexpr uint64 skinnedKeyBit = 1ull << 63u;
	constexpr uint64 translucentKeyBit = 1ull << 62u;
	const auto motionKey = [](const RenderObjectId& id, bool skinned, bool translucent)
		{
			return (id.GetKey() & ~(skinnedKeyBit | translucentKeyBit)) | (skinned ? skinnedKeyBit : 0ull) | (translucent ? translucentKeyBit : 0ull);
		};
	// 정점이 프레임마다 바뀔 수 있는 메시(동적 메시, 스플라인 변형 메시)는 형상 값을 함께 기록한다. 값이 바뀐 프레임은 이전 월드 행렬로
	// 이동량을 구할 수 없으므로 FindMoved가 돌려주지 않는다(정점이 매 프레임 바뀌는 메시는 늘 제외). 정점을 GeometryVersion을
	// 올리지 않고 바꾸는 메시는 알 수 없으므로 Mesh::SetStreamBuffer 같은 공개 API로만 바꿔야 한다.
	const auto getMotionStamp = [](const StaticDrawCommand& command)
		{
			uint64 stamp = command.motionStamp;
			if (command.mesh && (command.ownedMesh || command.mesh->IsDynamic()))
				stamp = CombineMotionStamp(stamp, MakeMotionStamp(command.mesh, command.mesh->GetGeometryVersion()));
			return stamp;
		};
	// 반투명 단계는 불투명 단계가 이미 기록한 이력(같은 프레임)을 읽기만 한다.
	if (!info.translucentPhase)
	{
		history.Begin();
		const auto record = [&](const vector<StaticDrawCommand>& statics, const vector<SkinnedDrawCommand>& skinneds, bool translucent)
			{
				for (const auto& command : statics)
				{
					if (command.objectId.IsValid())
						history.Record(motionKey(command.objectId, false, translucent), command.worldMatrix, nullptr, getMotionStamp(command));
				}
				for (const auto& command : skinneds)
				{
					if (command.objectId.IsValid()) history.Record(motionKey(command.objectId, true, translucent), command.worldMatrix, command.boneMatrices);
				}
			};
		record(staticCommands, skinnedCommands, false);
		if (info.transparentPass != INVALID_PASS_ID)
			record(findStatic(info.transparentPass), findSkinned(info.transparentPass), true);
		history.End();
	}

	const auto isReady = [](const Shader* shader) { return shader && shader->GetRHIShader(); };
	RHISampler* sampler = SamplerManager::Get().GetDefaultSampler();
	if (!info.draw || (!info.translucentPhase && !info.position) || !sampler || !isReady(info.pixelShader))
		return EResult::Success;

	RHIPipelineDesc desc;
	if (IsFailure(PreparePassPipelineDesc(renderPass, desc))) return EResult::Fail;
	desc.pipelineType = EPipelineType::Graphics;
	desc.pixelShader = info.pixelShader->GetRHIShader();
	desc.cullMode = ECullMode::None;
	// 반투명 단계는 G-Buffer 위치 대신 반투명 패스의 깊이로 불투명 물체에 가려진 곳을 거른다. 깊이는 쓰지 않는다.
	desc.depthStencilState.depthTestEnable = info.translucentPhase && desc.depthStencilAttachmentFormat != ETextureFormat::UNKNOWN;
	desc.depthStencilState.depthWriteEnable = false;
	desc.depthStencilState.depthCompareOp = ECompareOp::LessOrEqual;

	// motionVector.hlsli의 MotionConstants (b1, space3)
	struct MotionConstants
	{
		mat4 jitteredViewProjection;
		mat4 viewProjection;
		mat4 previousViewProjection;
		vec4 options; // x: 1이면 G-Buffer 위치 비교를 건너뛴다(반투명 단계)
	};
	const MotionConstants constants{ info.jitteredViewProjection, info.viewProjection, info.previousViewProjection,
		vec4(info.translucentPhase ? 1.0f : 0.0f, info.previousTime, 0.0f, 0.0f) };

	RHIPipeline* lastPipeline = nullptr;
	const auto bindPipeline = [&](Shader* vertexShader, const Mesh& mesh, size_t layoutCount)
		{
			const auto& layouts = mesh.GetInputLayoutDescs();
			if (layouts.size() < layoutCount) return false;
			desc.vertexShader = vertexShader->GetRHIShader();
			desc.inputLayouts.assign(layouts.begin(), layouts.begin() + layoutCount);
			RHIPipeline* pipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
			if (!pipeline) return false;
			if (pipeline == lastPipeline) return true;
			// 반투명 모션 패스는 Depth를 DSV로 사용하며 G-Buffer 깊이 비교를 건너뛰므로(options.x == 1) Depth SRV를 바인딩하지 않는다.
			RHITexture* positionTexture = info.translucentPhase ? nullptr : info.position;
			const EResult texBindResult = positionTexture
				? m_RHI->BindTextureSampler(positionTexture, sampler, MAX_MATERIAL_TEXTURE_SLOTS + 4)
				: m_RHI->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 4);
			if (IsFailure(m_RHI->BindPipeline(pipeline)) || IsFailure(m_RHI->BindConstantBuffer(&constants, sizeof(constants), 3)) ||
				IsFailure(texBindResult))
				return false;
			lastPipeline = pipeline;
			return true;
		};
	const auto draw = [&](Mesh& mesh, uint32 instanceCount)
		{
			return mesh.GetIndexBuffer() ? m_RHI->DrawIndexedInstanced(mesh.GetIndexCount(), instanceCount) : m_RHI->DrawInstanced(mesh.GetVertexCount(), instanceCount);
		};

	// 인스턴스 링 버퍼는 다른 패스와 함께 쓰므로 한도를 두고, 넘친 물체는 카메라 이동만 반영한다.
	// 정적 인스턴스(스플라인 배치 인스턴스 포함) 16384개, 스킨드 128개, 지형 16개까지 그린다.
	constexpr uint32 maxStaticInstances = MaxMotionStaticInstances;
	constexpr uint32 maxSkinnedDraws = MaxMotionSkinnedDraws;
	constexpr size_t maxBatch = 1024u;

	if (isReady(info.staticVertexShader))
	{
		struct MotionInstance
		{
			mat4 world;
			mat4 previousWorld;
		};
		vector<MotionInstance> batch;
		Mesh* batchMesh = nullptr;
		uint32 drawnInstances = 0;
		const auto flush = [&]()
			{
				if (batch.empty()) return true;
				const uint32 count = static_cast<uint32>(batch.size());
				const bool drawn = bindPipeline(info.staticVertexShader, *batchMesh, 1u) && IsSuccess(batchMesh->Bind(0)) &&
					IsSuccess(m_RHI->BindInstanceBuffer(batch.data(), count, sizeof(MotionInstance))) && IsSuccess(draw(*batchMesh, count));
				drawnInstances += count;
				batch.clear();
				return drawn;
			};

		const Frustum frustum = FrustumCuller::ExtractFrustum(info.jitteredViewProjection);
		for (const auto& command : staticCommands)
		{
			if (!command.mesh || command.heightfield || !command.objectId.IsValid()) continue;
			const auto* previous = history.FindMoved(motionKey(command.objectId, false, info.translucentPhase));
			if (!previous || command.mesh->IsSkinned() || command.mesh->GetTopology() != ETopology::TriangleList) continue;
			if (command.worldBounds && !FrustumCuller::TestBoundingBox(frustum, *command.worldBounds)) continue;
			// 저알파 반투명 표면이 배경 모션 벡터를 덮어쓰지 않도록 제외한다.
			if (info.translucentPhase && command.material)
			{
				MaterialConstants mc{};
				command.material->BuildMaterialConstants(mc);
				if (mc.baseColor.a < 0.25f) continue;
			}
			if (drawnInstances + batch.size() >= maxStaticInstances) break;

			if (command.mesh != batchMesh || batch.size() >= maxBatch)
			{
				if (!flush()) return EResult::Fail;
				batchMesh = command.mesh;
			}
			batch.push_back({ command.worldMatrix, previous->World });
		}
		if (!flush()) return EResult::Fail;
	}

	// 지형. 높이맵으로 정점을 옮기므로 별도 정점 셰이더로 그리며, 높이 배열이 아니라 월드 행렬만 움직인 경우를 다룬다.
	// 높이맵이 바뀐 프레임은 지형이 제출되지 않거나 형상 값이 달라 FindMoved에서 빠진다.
	if (!info.translucentPhase && isReady(info.terrainVertexShader))
	{
		constexpr uint32 maxTerrainDraws = MaxMotionTerrainDraws;
		struct TerrainMotionObject
		{
			mat4 world;
			mat4 previousWorld;
			vec4 heightfieldData; // x 최대 높이, yz 칸 간격 (terrainVS의 HeightfieldData와 같다)
		};
		uint32 drawCount = 0;
		for (const auto& command : staticCommands)
		{
			if (!command.mesh || !command.heightfield || !command.objectId.IsValid()) continue;
			const auto* previous = history.FindMoved(command.objectId.GetKey() & ~skinnedKeyBit);
			const auto& heightfield = *command.heightfield;
			if (!previous || !heightfield.heightmap || command.mesh->GetTopology() != ETopology::TriangleList) continue;
			if (drawCount >= maxTerrainDraws) break;

			if (!bindPipeline(info.terrainVertexShader, *command.mesh, 1u)) continue;
			const TerrainMotionObject object{ command.worldMatrix, previous->World, vec4(heightfield.maxHeight, heightfield.cellSpacing.x, heightfield.cellSpacing.y, 0.0f) };
			// 높이맵은 지형 G-Buffer 셰이더와 같은 슬롯(t8, space3)에 묶는다.
			if (IsFailure(m_RHI->BindConstantBuffer(&info.camera, sizeof(CameraBuffer), 0)) ||
				IsFailure(m_RHI->BindTexture(heightfield.heightmap.get(), TerrainHeightmapSlot)) ||
				(heightfield.holeMask && IsFailure(m_RHI->BindTexture(heightfield.holeMask.get(), TerrainHoleMaskSlot))) ||
				IsFailure(m_RHI->BindConstantBuffer(&object, sizeof(object), 1)) || IsFailure(command.mesh->Bind(0)) ||
				IsFailure(command.mesh->GetIndexBuffer() ? m_RHI->DrawIndexed(command.mesh->GetIndexCount()) : m_RHI->Draw(command.mesh->GetVertexCount())))
				return EResult::Fail;
			++drawCount;
		}
	}

	if (isReady(info.skinnedVertexShader))
	{
		constexpr size_t boneCount = 256u; // motionVectorSkinningVS의 BONE_COUNT
		struct MotionObject
		{
			mat4 world;
			mat4 previousWorld;
		};
		m_MotionPassScratchBones.resize(boneCount * 2u, mat4(1.0f));
		auto& bones = m_MotionPassScratchBones;
		const auto copyBones = [&](const vector<mat4>* source, size_t offset)
			{
				const size_t count = source ? std::min(source->size(), boneCount) : 0u;
				if (count > 0u) std::copy_n(source->begin(), count, bones.begin() + offset);
				std::fill(bones.begin() + offset + count, bones.begin() + offset + boneCount, mat4(1.0f));
			};

		uint32 drawCount = 0;
		for (const auto& command : skinnedCommands)
		{
			if (!command.mesh || !command.objectId.IsValid()) continue;
			const auto* previous = history.FindMoved(motionKey(command.objectId, true, info.translucentPhase));
			if (!previous || !command.mesh->IsSkinned() || command.mesh->GetTopology() != ETopology::TriangleList) continue;
			if (drawCount >= maxSkinnedDraws) break;

			if (!bindPipeline(info.skinnedVertexShader, *command.mesh, 3u)) continue;
			copyBones(command.boneMatrices, 0u);
			copyBones(&previous->Bones, boneCount);
			const MotionObject object{ command.worldMatrix, previous->World };
			if (IsFailure(m_RHI->BindConstantBuffer(&object, sizeof(object), 1)) || IsFailure(command.mesh->Bind(0)) ||
				IsFailure(m_RHI->BindInstanceBuffer(bones.data(), static_cast<uint32>(bones.size()), sizeof(mat4))) || IsFailure(draw(*command.mesh, 1u)))
				return EResult::Fail;
			++drawCount;
		}
	}

	// 근거리 바람·강우 식생의 정점 변위 모션 벡터를 그린다.
	if (!info.translucentPhase && isReady(info.foliageVertexShader))
	{
		const bool hasWindOrRain = info.camera.foliageWind.directionSpeedStrength.w > 0.0f || info.camera.weatherParams.z > 0.01f;
		const auto foliageIt = m_FoliageDrawCommands.find(info.geometryPass);
		if (hasWindOrRain && foliageIt != m_FoliageDrawCommands.end() && !foliageIt->second.empty())
		{
			struct FoliageMeshDrawData
			{
				vec3 minBounds{ 0.0f };
				f32 pad0 = 0.0f;
				vec3 maxBounds{ 0.0f };
				f32 pad1 = 0.0f;
				FoliageTreeSpace treeSpace{};
			};
			static_assert(sizeof(FoliageMeshDrawData) == 176);

			(void)m_RHI->BindConstantBuffer(&info.camera, sizeof(CameraBuffer), 0);
			constexpr uint32 FoliageTrailSlot = MAX_MATERIAL_TEXTURE_SLOTS + 23;
			RHITexture* trailTexture = nullptr;
			if (const auto trailIt = m_FoliageTrail.find(info.geometryPass); trailIt != m_FoliageTrail.end())
				trailTexture = trailIt->second;
			if (trailTexture)
				(void)m_RHI->BindTexture(trailTexture, FoliageTrailSlot);

			const Frustum frustum = FrustumCuller::ExtractFrustum(info.jitteredViewProjection);
			constexpr f32 maxFoliageMotionDistSq = 45.0f * 45.0f;
			uint32 totalFoliageInstances = 0u;
			vector<InstanceData> batch;
			batch.reserve(maxBatch);

			for (const auto& drawBatch : foliageIt->second)
			{
				if (!drawBatch.source || drawBatch.source->instances.empty()) continue;
				const auto& source = *drawBatch.source;
				Mesh* mesh = source.meshes[0];
				if (!mesh || mesh->GetTopology() != ETopology::TriangleList) continue;
				if (source.bounds && !FrustumCuller::TestBoundingBox(frustum, *source.bounds)) continue;
				if (!bindPipeline(info.foliageVertexShader, *mesh, mesh->GetInputLayoutDescs().size())) continue;

				FoliageMeshDrawData meshDrawData{};
				if (source.treeSpace)
					meshDrawData.treeSpace = *source.treeSpace;
				(void)m_RHI->BindConstantBuffer(&meshDrawData, sizeof(meshDrawData), 1);
				if (IsFailure(mesh->Bind(0))) continue;

				batch.clear();
				for (const auto& gpuInst : source.instances)
				{
					const vec3 delta = vec3(gpuInst.centerRadius) - info.camera.cameraPosition;
					if (glm::dot(delta, delta) > maxFoliageMotionDistSq) continue;
					if (totalFoliageInstances >= maxStaticInstances) break;
					batch.push_back(gpuInst.instance);
					++totalFoliageInstances;
					if (batch.size() >= maxBatch)
					{
						const uint32 count = static_cast<uint32>(batch.size());
						if (IsFailure(m_RHI->BindInstanceBuffer(batch.data(), count, sizeof(InstanceData))) || IsFailure(draw(*mesh, count)))
							return EResult::Fail;
						batch.clear();
					}
				}
				if (!batch.empty())
				{
					const uint32 count = static_cast<uint32>(batch.size());
					if (IsFailure(m_RHI->BindInstanceBuffer(batch.data(), count, sizeof(InstanceData))) || IsFailure(draw(*mesh, count)))
						return EResult::Fail;
					batch.clear();
				}
				if (totalFoliageInstances >= maxStaticInstances) break;
			}
			if (trailTexture)
				(void)m_RHI->BindTexture(nullptr, FoliageTrailSlot);
		}
	}
	return EResult::Success;
}
