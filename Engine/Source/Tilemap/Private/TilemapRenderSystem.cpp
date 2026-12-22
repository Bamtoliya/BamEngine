#include "TilemapRenderSystem.h"
#include "ComponentEnable.h"
#include "WorldComponents.h"
#include "TilemapComponent.h"
#include "Sprite.h"
#include "Mesh.h"
#include "MaterialInterface.h"
#include "Renderer.h"
#include "RenderPass.h"
#include "Scene.h"
#include "PickingManager.h"
#include "ResourceManager.h"
#include "RuntimeSystemRegistry.h"
#include <algorithm>

namespace Engine
{
namespace
{
	// 코어 RuntimeSystemManifest에 직접 결합하지 않고 Rendering 슬롯에 자가 등록한다.
	const ScopedRuntimeSystemRegistrar s_TilemapRenderSystemRegistrar([]()
	{
		RuntimeSystemRegistration reg;
		reg.Name = "TilemapRenderSystem";
		reg.Owner = "com.bam.tilemap";
		reg.Slot = ERuntimeSystemSlot::Rendering;
		reg.Priority = -10;
		reg.TargetMask = static_cast<uint8>(ERuntimeSystemTarget::All);
		reg.TypeIndex = std::type_index(typeid(TilemapRenderSystem));
		reg.Factory = [](SystemManager& manager) -> bool
		{
			return static_cast<bool>(manager.AddSystem<TilemapRenderSystem>());
		};
		return reg;
	}());
}

EResult TilemapRenderSystem::Initialize(void* arg)
{
	(void)arg;
	return EResult::Success;
}

void TilemapRenderSystem::Free()
{
}

TilemapRenderSystem* TilemapRenderSystem::Create(void* arg)
{
	auto* instance = new TilemapRenderSystem();
	if (IsFailure(instance->Initialize(arg)))
	{
		instance->Free();
		delete instance;
		return nullptr;
	}
	return instance;
}

void TilemapRenderSystem::OnSubmit(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	(void)registry;
	(void)dt;

	auto& renderer = Renderer::Get();
	const auto geometryTargets = renderer.CollectSpriteViewportCameras();
	if (geometryTargets.empty()) return;

	m_Batcher.Begin();

	for (Scene* scene : activeScenes)
	{
		if (!scene) continue;

		auto view = scene->GetRegistry().view<TilemapComponent, WorldTransformComponent, FlagComponent>();

		for (auto [entity, tilemap, worldTransform, flag] : view.each())
		{
			if (!IsComponentEnabled<TilemapComponent>(scene->GetRegistry(), entity)) continue;
			if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;

			// 씬 로드 후 저장된 타일 목록으로부터 런타임 청크 자동 복원
			if (tilemap.chunks.empty() && !tilemap.savedTiles.empty())
			{
				const_cast<TilemapComponent&>(tilemap).RestoreFromSavedTiles();
			}

			Mesh* mesh = tilemap.meshHandle.Get();
			MaterialInterface* material = tilemap.materialHandle.Get();

			if (!mesh)
			{
				static ResourceHandle<Mesh> defaultMesh = ResourceManager::Get().GetResourceHandle<Mesh>(L"Engine://Mesh/Quad");
				if (!defaultMesh.IsValid())
					defaultMesh = ResourceManager::Get().GetResourceHandle<Mesh>(L"Resources/Mesh/Quad.bammesh");
				mesh = defaultMesh.Get();
			}

			if (!material)
			{
				static ResourceHandle<MaterialInterface> defaultMat = ResourceManager::Get().GetResourceHandle<MaterialInterface>(L"Engine://Material/SpriteMaterial.bammat.json");
				if (!defaultMat.IsValid())
					defaultMat = ResourceManager::Get().GetResourceHandle<MaterialInterface>(L"Resources/Material/SpriteMaterial.bammat.json");
				material = defaultMat.Get();
			}

			if (!mesh || !material) continue;

			const mat4& worldMatrix = worldTransform.worldMatrix;
			const uint32 pickingId = PickingManager::RegisterPickingEntityIfActive<TilemapComponent>(scene, entity);

			for (const auto& target : geometryTargets)
			{
				if (!target.renderPass->IsAcceptsBlendMode(material->GetBlendMode())) continue;

				// 청크 순회
				for (const auto& [chunkKey, chunk] : tilemap.chunks)
				{
					if (!chunk.hasTiles) continue;

					const int32 cx = static_cast<int32>(chunkKey >> 32);
					const int32 cy = static_cast<int32>(chunkKey & 0xFFFFFFFF);

					for (int32 ly = 0; ly < CHUNK_SIZE; ++ly)
					{
						for (int32 lx = 0; lx < CHUNK_SIZE; ++lx)
						{
							const int32 idx = ly * CHUNK_SIZE + lx;
							const auto& cell = chunk.tiles[idx];

							const auto& spriteHandle = tilemap.ResolveTileSprite(cell);
							if (!spriteHandle.IsValid()) continue;
							auto* sprite = spriteHandle.Get();
							if (!sprite) continue;
							auto* texture = sprite->GetTexture();
							if (!texture || !texture->GetRHITexture()) continue;

							const int32 gx = cx * CHUNK_SIZE + lx;
							const int32 gy = cy * CHUNK_SIZE + ly;

							const vec2 cellPos = tilemap.CellToWorld(gx, gy);
							const vec2 cellSize = tilemap.cellSize;
							const vec2 tileCenter = cellPos + cellSize * 0.5f;

							const mat4 localQuad = glm::translate(mat4(1.0f), vec3(tileCenter, 0.0f)) *
							                       glm::scale(mat4(1.0f), vec3(cellSize * 0.5f, 1.0f));

							SpriteDrawCommand command;
							command.mesh = mesh;
							command.texture = texture;
							command.material = material;
							command.color = cell.color;
							command.uvTransform = sprite->GetUVTransform();
							command.pickingId = pickingId;
							command.sortingLayerID = tilemap.sortingLayerID;
							command.orderInLayer = tilemap.orderInLayer;
							command.worldMatrix = worldMatrix * localQuad;

							m_Batcher.DrawSprite(command, target.renderPass->GetID());
						}
					}
				}
			}
		}
	}

	m_Batcher.Flush();
}

} // namespace Engine
